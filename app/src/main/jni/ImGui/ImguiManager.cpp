#include "ImguiManager.h"
#include "imgui.h"
#include "main.h"
#include "backends/imgui_impl_android.h"
#include "backends/imgui_impl_opengl3.h"
#include "font/font.h"
#include "MinecraftGame.h"
#include "Minecraft.h"
#include "LevelData.h"
#include "ImGuiInputIME.h"
#include <mutex>
#include <thread>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <jni.h>
#include <android/input.h>
#include <android/native_window_jni.h>
#include <android/sensor.h>
#include "xhook/xhook.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

// ==========================================
// Spine（加载 / 渲染 / 天空盒替换，见 SpineMain.h/.cpp）
// ==========================================
#include "SpineMain.h"
#include "ModMenu.h"
#include "im_anim.h"
#include <string>
#include <vector>

// ============ 设置界面检测（把 Mod 选项放进 MC 设置）============
static void SettingLog(const char* fmt, ...) {
    FILE* f = fopen("/storage/emulated/0/games/com.mojang/setting_screenlog.txt", "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputs("\n", f);
    fclose(f);
}

bool g_isSettingsScreen = false;
static void* g_optionsVtable = nullptr;
typedef void (*ScreenTickFn)(void* self, int a, int b);
static ScreenTickFn o_screenTick = nullptr;

static int g_tickCalls = 0;
static void hook_screenTick(void* self, int a, int b) {
    if (g_tickCalls < 5) { AddLog("[UI] tick被调用 self=%p", self); g_tickCalls++; }
    if (g_optionsVtable && *(void**)self == g_optionsVtable) {
        g_isSettingsScreen = true;
    }
    if (o_screenTick) o_screenTick(self, a, b);
}

typedef void (*GenOptFn)(void* self);
static GenOptFn o_genOpt = nullptr;

static void hook_genOpt(void* self) {
    if (o_genOpt) o_genOpt(self);
    // 生成分类之后：读 pane vector（偏移 *(this+0x30) + 0x8c/0x90/0x94）
    void* sub = *(void**)((char*)self + 0x30);
    if (sub) {
        void* begin = *(void**)((char*)sub + 0x8c);
        void* end   = *(void**)((char*)sub + 0x90);
        void* cap   = *(void**)((char*)sub + 0x94);
        int count = (int)(((char*)end - (char*)begin) / 8);
        SettingLog("generateOptionScreens: sub=%p begin=%p end=%p cap=%p pane数=%d", sub, begin, end, cap, count);
    }
}

typedef void (*RenderFn)(void* self, void* ctx);
static RenderFn o_render = nullptr;
static RenderFn o_setupRender = nullptr;
static void* g_currentScreen = nullptr;
static void* g_prevScreen = nullptr;
double g_transitionStart = -1.0;

static int g_renderCalls = 0;
static int g_setupCalls = 0;
static void hook_render(void* self, void* ctx) {
    if (g_renderCalls < 5) { AddLog("[UI] render被调用 self=%p", self); g_renderCalls++; }
    g_currentScreen = self;
    if (o_render) o_render(self, ctx);
}
typedef void (*PopScreenFn)(void* self, void* screen, int flag);
static PopScreenFn o_popScreen = nullptr;
bool g_screenChanged = false;
static void hook_popScreen(void* self, void* screen, int flag) {
    g_screenChanged = true;
    if (o_popScreen) o_popScreen(self, screen, flag);
}
static void hook_setupRender(void* self, void* ctx) {
    if (g_setupCalls < 5) { AddLog("[UI] setupAndRender被调用 self=%p", self); g_setupCalls++; }
    g_currentScreen = self;
    if (o_setupRender) o_setupRender(self, ctx);
}

void ScreenHook() {
    g_optionsVtable = Main::findSymbol("_ZTV13OptionsScreen");
    void* sym = Main::findSymbol("_ZN10ScreenView4tickEii");
    if (!sym) { AddLog("[UI] 找不到 ScreenView::tick"); return; }
    if (!shadowhook_hook_func_addr(sym, (void*)hook_screenTick, (void**)&o_screenTick)) {
        AddLog("[UI] 钩挂 ScreenView::tick 失败");
        return;
    }
    AddLog("[UI] 已钩挂 ScreenView::tick（检测设置界面）");
    void* gensym = Main::findSymbol("_ZN13OptionsScreen21generateOptionScreensEv");
    if (gensym && shadowhook_hook_func_addr(gensym, (void*)hook_genOpt, (void**)&o_genOpt)) {
        AddLog("[UI] 已钩挂 generateOptionScreens（写 setting_screenlog.txt）");
    }
    void* r = Main::findSymbol("_ZN10ScreenView6renderER13ScreenContext");
    if (r && shadowhook_hook_func_addr(r, (void*)hook_render, (void**)&o_render)) {
        AddLog("[UI] 已钩挂 ScreenView::render（屏幕切换过渡）");
    }
    void* sr = Main::findSymbol("_ZN10ScreenView14setupAndRenderER15UIScreenContext");
    if (sr && shadowhook_hook_func_addr(sr, (void*)hook_setupRender, (void**)&o_setupRender)) {
        AddLog("[UI] 已钩挂 ScreenView::setupAndRender（屏幕切换过渡）");
    }
    void* ps = Main::findSymbol("_ZN13ScreenChooser9popScreenER14AbstractScreeni");
    if (ps && shadowhook_hook_func_addr(ps, (void*)hook_popScreen, (void**)&o_popScreen)) {
        AddLog("[UI] 已钩挂 ScreenChooser::popScreen（屏幕切换过渡）");
    }
}

// ============ 按键显示（检测游戏内移动）============
extern int imgui_Width;
extern int imgui_Height;
float g_moveX = 0.0f, g_moveY = 0.0f;
bool g_sneaking = false, g_jumping = false;
float g_lmbFlash = 0.0f, g_rmbFlash = 0.0f;

// 可调配置
static float kd_size = 46.0f;    // 键大小
static float kd_x = 0.5f;        // 屏幕位置比例 0~1
static float kd_y = 0.74f;
static float kd_hiR = 1.0f, kd_hiG = 0.85f, kd_hiB = 0.2f;  // 高亮色(黄)
static float kd_loR = 0.14f, kd_loG = 0.15f, kd_loB = 0.18f; // 不高亮色(深灰)
static float kd_alpha = 0.55f;   // 透明度

static const char* kKeyCfg = "/storage/emulated/0/games/com.mojang/keydisplay_config.txt";
void KeyDisplayLoadConfig() {
    FILE* f = fopen(kKeyCfg, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (strncmp(line, "size=", 5) == 0) kd_size = (float)atof(line + 5);
        else if (strncmp(line, "x=", 2) == 0) kd_x = (float)atof(line + 2);
        else if (strncmp(line, "y=", 2) == 0) kd_y = (float)atof(line + 2);
        else if (strncmp(line, "hiR=", 4) == 0) kd_hiR = (float)atof(line + 4);
        else if (strncmp(line, "hiG=", 4) == 0) kd_hiG = (float)atof(line + 4);
        else if (strncmp(line, "hiB=", 4) == 0) kd_hiB = (float)atof(line + 4);
        else if (strncmp(line, "loR=", 4) == 0) kd_loR = (float)atof(line + 4);
        else if (strncmp(line, "loG=", 4) == 0) kd_loG = (float)atof(line + 4);
        else if (strncmp(line, "loB=", 4) == 0) kd_loB = (float)atof(line + 4);
        else if (strncmp(line, "alpha=", 6) == 0) kd_alpha = (float)atof(line + 6);
    }
    fclose(f);
}
static void KeyDisplaySaveConfig() {
    FILE* f = fopen(kKeyCfg, "w");
    if (!f) return;
    fprintf(f, "size=%f\nx=%f\ny=%f\nhiR=%f\nhiG=%f\nhiB=%f\nloR=%f\nloG=%f\nloB=%f\nalpha=%f\n",
        kd_size, kd_x, kd_y, kd_hiR, kd_hiG, kd_hiB, kd_loR, kd_loG, kd_loB, kd_alpha);
    fclose(f);
}

// 检测钩子：MoveInputHandler::tick 读移动向量/潜行/跳跃
typedef void (*MoveTickFn)(void* self, void* player);
static MoveTickFn o_moveTick = nullptr;
static void hook_moveTick(void* self, void* player) {
    if (o_moveTick) o_moveTick(self, player);
    g_moveX = *(float*)((char*)self + 0x5c);
    g_moveY = *(float*)((char*)self + 0x60);
    g_sneaking = (*(unsigned char*)((char*)self + 0x4e) != 0);
    g_jumping = (*(unsigned char*)((char*)self + 0x43) != 0);
}
typedef void (*SwingFn)(void* self);
static SwingFn o_swing = nullptr;
static void hook_swing(void* self) {
    g_lmbFlash = 0.25f;
    if (o_swing) o_swing(self);
}
typedef void (*UseItemFn)(void* self, void* player, void* item);
static UseItemFn o_useItem = nullptr;
static void hook_useItem(void* self, void* player, void* item) {
    g_rmbFlash = 0.25f;
    if (o_useItem) o_useItem(self, player, item);
}

void KeyDisplayHook() {
    void* mt = Main::findSymbol("_ZN16MoveInputHandler4tickER11LocalPlayer");
    if (mt && shadowhook_hook_func_addr(mt, (void*)hook_moveTick, (void**)&o_moveTick))
        AddLog("[UI] 已钩挂 MoveInputHandler::tick（按键显示）");
    void* sw = Main::findSymbol("_ZN11LocalPlayer5swingEv");
    if (sw && shadowhook_hook_func_addr(sw, (void*)hook_swing, (void**)&o_swing))
        AddLog("[UI] 已钩挂 LocalPlayer::swing（LMB）");
    void* ui = Main::findSymbol("_ZN8GameMode7useItemER6PlayerR12ItemInstance");
    if (ui && shadowhook_hook_func_addr(ui, (void*)hook_useItem, (void**)&o_useItem))
        AddLog("[UI] 已钩挂 GameMode::useItem（RMB）");
}

// 画一个键
static void DrawKey(ImVec2 c, const char* label, bool on) {
    float s = kd_size;
    ImVec2 pmin(c.x - s * 0.5f, c.y - s * 0.5f);
    ImVec2 pmax(c.x + s * 0.5f, c.y + s * 0.5f);
    ImU32 col = on ? ImGui::GetColorU32(ImVec4(kd_hiR, kd_hiG, kd_hiB, kd_alpha))
                   : ImGui::GetColorU32(ImVec4(kd_loR, kd_loG, kd_loB, kd_alpha));
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    dl->AddRectFilled(pmin, pmax, col, 8.0f);
    dl->AddRect(pmin, pmax, ImGui::GetColorU32(ImVec4(1, 1, 1, kd_alpha * 0.5f)), 8.0f, 0, 1.5f);
    ImVec2 ts = ImGui::CalcTextSize(label);
    dl->AddText(ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f),
        ImGui::GetColorU32(ImVec4(1, 1, 1, (kd_alpha < 0.5f ? 0.9f : kd_alpha))), label);
}

// 画整块按键显示
static void DrawKeyDisplay() {
    if (kd_size < 10.0f) return;
    float s = kd_size;
    float cx = (float)imgui_Width * kd_x;
    float cy = (float)imgui_Height * kd_y;
    bool W = g_moveY > 0.1f, S = g_moveY < -0.1f, A = g_moveX < -0.1f, D = g_moveX > 0.1f;
    bool LMB = g_lmbFlash > 0.0f, RMB = g_rmbFlash > 0.0f;
    DrawKey(ImVec2(cx, cy - s * 0.6f), "W", W);
    DrawKey(ImVec2(cx - s, cy + s * 0.4f), "A", A);
    DrawKey(ImVec2(cx, cy + s * 0.4f), "S", S);
    DrawKey(ImVec2(cx + s, cy + s * 0.4f), "D", D);
    float by = cy + s * 1.7f;
    DrawKey(ImVec2(cx - s * 1.5f, by), "LMB", LMB);
    DrawKey(ImVec2(cx - s * 0.5f, by), "RMB", RMB);
    DrawKey(ImVec2(cx + s * 0.5f, by), "Shift", g_sneaking);
    DrawKey(ImVec2(cx + s * 1.5f, by), "Jump", g_jumping);
}
// ==========================================


int imgui_Width = 0;
int imgui_Height = 0;

// Vsync + 渲染缩放开关（DrawOtherPanel 和 my_glViewport 都用）
static bool  g_vsync = true;
static float g_renderScale = 1.0f;
static void graphicsLoadConfig();
static void graphicsSaveConfig();

std::mutex imgui_ImGuiMutex;

void ImGui_ImplAndroid_UpdateDeltaTime() {
    static double g_Time = 0.0;
    ImGuiIO& io = ImGui::GetIO();
    struct timespec current_timepiece {};
    clock_gettime(CLOCK_MONOTONIC, &current_timepiece);
    double current_time = (double)(current_timepiece.tv_sec) + (current_timepiece.tv_nsec / 1000000000.0);
    io.DeltaTime = g_Time > 0.0 ? (float)(current_time - g_Time) : (float)(1.0f / 60.0f);
    g_Time = current_time;
}



// ==========================================
// 面板内容（右侧显示）
// ==========================================
static void DrawSpinePanel() {
    static std::string s_browsePath = "/storage/emulated/0";
    static std::vector<std::string> s_subdirs;
    static bool s_browseHasSpine = false;
    static bool s_browseDirty = true;

    bool cfgChanged = false;
    cfgChanged |= ImGui::Checkbox("替换标题页天空盒", &g_replaceSkybox);
    cfgChanged |= ImGui::Checkbox("启用 Spine", &g_spineEnabled);
    cfgChanged |= ImGui::Checkbox("全屏", &g_spineFullscreen);
    cfgChanged |= ImGui::SliderFloat("缩放", &g_spineScaleMul, 0.2f, 3.0f);
    cfgChanged |= ImGui::SliderFloat("X 偏移", &g_spineOffsetX, -0.5f, 0.5f);
    cfgChanged |= ImGui::SliderFloat("Y 偏移", &g_spineOffsetY, -0.5f, 0.5f);
    if (cfgChanged) SpineSaveConfig();

    if (SpineIsLoaded()) {
        ImGui::TextColored(ImVec4(0, 1, 0, 1), "已加载: %s", SpineAnimName().c_str());
        ImGui::TextColored(ImVec4(0.7f, 0.7f, 0.7f, 1), "文件夹: %s", SpineLoadedFolder().c_str());

        if (ImGui::BeginCombo("动画", SpineAnimName().c_str())) {
            std::vector<std::string> anims = SpineGetAnimations();
            for (size_t i = 0; i < anims.size(); i++) {
                bool sel = (anims[i] == SpineAnimName());
                if (ImGui::Selectable(anims[i].c_str(), sel)) {
                    SpineSetAnimation(anims[i]);
                    SpineSaveConfig();
                }
                if (sel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }

        if (ImGui::Button("卸载 Spine")) { SpineUnload(); SpineSaveConfig(); }
    } else {
        ImGui::TextColored(ImVec4(1, 0, 0, 1), "未加载");
    }
    ImGui::Separator();

    if (s_browseDirty) {
        s_browseDirty = false;
        if (!SpineListSubdirs(s_browsePath, s_subdirs)) {
            s_browsePath = "/storage/emulated/0";
            SpineListSubdirs(s_browsePath, s_subdirs);
        }
        s_browseHasSpine = SpineFolderHasSpine(s_browsePath);
    }

    ImGui::Text("目录: %s", s_browsePath.c_str());
    if (ImGui::Button("上一级")) {
        size_t pos = s_browsePath.find_last_of('/');
        if (pos != std::string::npos) {
            s_browsePath = (pos == 0) ? "/" : s_browsePath.substr(0, pos);
            s_browseDirty = true;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("刷新")) s_browseDirty = true;

    ImGui::BeginChild("dirs", ImVec2(0, 150), true);
    for (size_t i = 0; i < s_subdirs.size(); i++) {
        std::string name = s_subdirs[i];
        size_t pos = name.find_last_of('/');
        if (pos != std::string::npos) name = name.substr(pos + 1);
        if (ImGui::Selectable(name.c_str(), false)) {
            s_browsePath = s_subdirs[i];
            s_browseDirty = true;
        }
    }
    ImGui::EndChild();

    ImGui::Separator();
    if (s_browseHasSpine) {
        if (ImGui::Button("加载此文件夹")) {
            SpineLoadFromFolder(s_browsePath);
            SpineSaveConfig();
        }
    } else {
        ImGui::TextColored(ImVec4(1, 0.7f, 0, 1), "当前文件夹没有 Spine 资源");
    }
}

static void DrawOtherPanel() {
    ImGui::Text("FPS: %.1f", ImGui::GetIO().Framerate);
    ImGui::Text("Resolution: %dx%d", imgui_Width, imgui_Height);
    static bool s_cfgLoaded = false;
    if (!s_cfgLoaded) { s_cfgLoaded = true; graphicsLoadConfig(); }

    bool gfxChanged = false;
    gfxChanged |= ImGui::Checkbox("Vsync", &g_vsync);
    gfxChanged |= ImGui::SliderFloat("渲染缩放", &g_renderScale, 0.25f, 1.0f, "%.2f");
    if (gfxChanged) graphicsSaveConfig();
    ImGui::Separator();

    ImGui::TextColored(ImVec4(0.6f, 0.9f, 1.0f, 1.0f), "按键显示");
    bool kdChanged = false;
    kdChanged |= ImGui::SliderFloat("大小", &kd_size, 20.0f, 90.0f, "%.0f");
    kdChanged |= ImGui::SliderFloat("X位置", &kd_x, 0.0f, 1.0f, "%.2f");
    kdChanged |= ImGui::SliderFloat("Y位置", &kd_y, 0.0f, 1.0f, "%.2f");
    kdChanged |= ImGui::SliderFloat("高亮R", &kd_hiR, 0.0f, 1.0f, "%.2f");
    kdChanged |= ImGui::SliderFloat("高亮G", &kd_hiG, 0.0f, 1.0f, "%.2f");
    kdChanged |= ImGui::SliderFloat("高亮B", &kd_hiB, 0.0f, 1.0f, "%.2f");
    kdChanged |= ImGui::SliderFloat("不高亮R", &kd_loR, 0.0f, 1.0f, "%.2f");
    kdChanged |= ImGui::SliderFloat("不高亮G", &kd_loG, 0.0f, 1.0f, "%.2f");
    kdChanged |= ImGui::SliderFloat("不高亮B", &kd_loB, 0.0f, 1.0f, "%.2f");
    kdChanged |= ImGui::SliderFloat("透明度", &kd_alpha, 0.05f, 1.0f, "%.2f");
    if (kdChanged) KeyDisplaySaveConfig();
    ImGui::Separator();

    static char text[32] = "Text";
    if (ImGuiIME::InputText("Input", text, sizeof(text))) {
        LOGD("Input: %s", text);
    }
    if (ImGui::Button("收起键盘")) {
        ImGuiIME::HideKeyboard();
    }
    if (ImGui::Button("Test")) {
        auto* mcc = MinecraftClient::getInstance();
        auto* guiData = mcc->getGuiData();
        if (guiData) guiData->displayClientMessage("Hello World");
    }
}

// ========== Vsync + 渲染缩放（glViewport 钩子）==========
typedef void (*glViewportFn)(GLint x, GLint y, GLsizei w, GLsizei h);
static glViewportFn o_glViewport = nullptr;

// ---- 渲染缩放拉伸（游戏渲染到小 FBO，再放大到全屏，不读后备缓冲）----
#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER 0x8D40
#endif
#ifndef GL_COLOR_ATTACHMENT0
#define GL_COLOR_ATTACHMENT0 0x8CE0
#endif
#ifndef GL_READ_FRAMEBUFFER
#define GL_READ_FRAMEBUFFER 0x8CA8
#endif
#ifndef GL_DRAW_FRAMEBUFFER
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#endif
#ifndef GL_READ_FRAMEBUFFER_BINDING
#define GL_READ_FRAMEBUFFER_BINDING 0x8CA6
#endif
#ifndef GL_DRAW_FRAMEBUFFER_BINDING
#define GL_DRAW_FRAMEBUFFER_BINDING 0x8CA7
#endif
#ifndef GL_RENDERBUFFER
#define GL_RENDERBUFFER 0x8D41
#endif
#ifndef GL_DEPTH_COMPONENT16
#define GL_DEPTH_COMPONENT16 0x81A5
#endif
#ifndef GL_DEPTH_ATTACHMENT
#define GL_DEPTH_ATTACHMENT 0x8D00
#endif
#ifndef GL_FRAMEBUFFER_COMPLETE
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#endif
extern "C" {
void glGenFramebuffers(GLsizei n, GLuint* framebuffers);
void glBindFramebuffer(GLenum target, GLuint framebuffer);
void glFramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level);
void glGenRenderbuffers(GLsizei n, GLuint* renderbuffers);
void glBindRenderbuffer(GLenum target, GLuint renderbuffer);
void glRenderbufferStorage(GLenum target, GLenum internalformat, GLsizei width, GLsizei height);
void glFramebufferRenderbuffer(GLenum target, GLenum attachment, GLenum renderbuffertarget, GLuint renderbuffer);
GLenum glCheckFramebufferStatus(GLenum target);
void glBlitFramebuffer(GLint sx0, GLint sy0, GLint sx1, GLint sy1, GLint dx0, GLint dy0, GLint dx1, GLint dy1, GLbitfield mask, GLenum filter);
}

static GLuint g_scaleFBO = 0, g_scaleTex = 0, g_scaleDepth = 0;
static int    g_scaleW = 0, g_scaleH = 0;

static void scaleEnsureFBO(int sw, int sh) {
    if (sw < 1) sw = 1; if (sh < 1) sh = 1;
    if (!g_scaleFBO) {
        glGenFramebuffers(1, &g_scaleFBO);
        glGenTextures(1, &g_scaleTex);
        glGenRenderbuffers(1, &g_scaleDepth);
    }
    if (sw == g_scaleW && sh == g_scaleH && g_scaleTex) return;
    // 保存/恢复纹理绑定，避免干扰游戏渲染
    GLint saveTex = 0; glGetIntegerv(GL_TEXTURE_BINDING_2D, &saveTex);
    glBindTexture(GL_TEXTURE_2D, g_scaleTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, sw, sh, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindFramebuffer(GL_FRAMEBUFFER, g_scaleFBO);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_scaleTex, 0);
    glBindRenderbuffer(GL_RENDERBUFFER, g_scaleDepth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, sw, sh);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, g_scaleDepth);
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (st != GL_FRAMEBUFFER_COMPLETE) {
        // 深度格式不支持等情况 → 分离深度，退回无深度（避免冻结）
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, 0);
        AddLog("[Scale] FBO 不完整 0x%x，已退回无深度", st);
    }
    glBindTexture(GL_TEXTURE_2D, (GLuint)saveTex);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    g_scaleW = sw; g_scaleH = sh;
}

// 钩 glBindFramebuffer：游戏绑 framebuffer 0 时重定向到小 FBO
typedef void (*glBindFramebufferFn)(GLenum target, GLuint framebuffer);
static glBindFramebufferFn o_glBindFramebuffer = nullptr;

static void my_glBindFramebuffer(GLenum target, GLuint fb) {
    if (g_renderScale < 0.999f && fb == 0 && imgui_Width > 0 && imgui_Height > 0) {
        int sw = (int)(imgui_Width * g_renderScale + 0.5f);
        int sh = (int)(imgui_Height * g_renderScale + 0.5f);
        scaleEnsureFBO(sw, sh);
        if (g_scaleFBO) fb = g_scaleFBO;
    }
    if (o_glBindFramebuffer) o_glBindFramebuffer(target, fb);
}

// 每帧（eglSwapBuffers 里）：把小 FBO 拉伸到全屏
static void applyRenderScale(int W, int H) {
    if (g_renderScale >= 0.999f || !g_scaleFBO) return;
    GLint saveRead = 0, saveDraw = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &saveRead);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &saveDraw);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, g_scaleFBO);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, g_scaleW, g_scaleH, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);  // 恢复默认 framebuffer（否则 ImGui 画进小 FBO，球/面板消失）
}

// 磨砂噪点纹理（程序生成，静态）
static GLuint g_noiseTex = 0;
static void generateNoiseTexture() {
    if (g_noiseTex) return;
    const int N = 128;
    static unsigned char noise[128 * 128 * 4];
    srand(12345);
    for (int i = 0; i < N * N; i++) {
        unsigned char v = (unsigned char)(rand() & 255);
        noise[i * 4 + 0] = v; noise[i * 4 + 1] = v; noise[i * 4 + 2] = v; noise[i * 4 + 3] = 255;
    }
    glGenTextures(1, &g_noiseTex);
    glBindTexture(GL_TEXTURE_2D, g_noiseTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, noise);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glBindTexture(GL_TEXTURE_2D, 0);
}

// 磨砂玻璃背景：深色半透明底 + 噪点颗粒（不涉及游戏画面）
static void DrawFrostedBg(float rounding) {
    generateNoiseTexture();
    if (!g_noiseTex) return;
    ImVec2 pmin = ImGui::GetWindowPos();
    ImVec2 pmax = ImVec2(pmin.x + ImGui::GetWindowSize().x, pmin.y + ImGui::GetWindowSize().y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(pmin, pmax, ImGui::GetColorU32(ImVec4(0.10f, 0.13f, 0.18f, 0.72f)), rounding);
    float w = pmax.x - pmin.x, h = pmax.y - pmin.y;
    ImVec2 uv1 = ImVec2(w / 64.0f, h / 64.0f);
    dl->AddImageRounded((ImTextureID)(intptr_t)g_noiseTex, pmin, pmax, ImVec2(0, 0), uv1,
        ImGui::GetColorU32(ImVec4(1.0f, 1.0f, 1.0f, 0.08f)), rounding);
}

// ---- 配置读写 ----
static const char* kGfxConfig = "/storage/emulated/0/games/com.mojang/graphics_config.txt";
static void graphicsLoadConfig() {
    FILE* f = fopen(kGfxConfig, "r");
    if (!f) return;
    char line[64];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (strncmp(line, "vsync=", 6) == 0) g_vsync = (atoi(line + 6) != 0);
        else if (strncmp(line, "scale=", 6) == 0) g_renderScale = (float)atof(line + 6);
    }
    fclose(f);
}
static void graphicsSaveConfig() {
    FILE* f = fopen(kGfxConfig, "w");
    if (!f) return;
    fprintf(f, "vsync=%d\n", g_vsync ? 1 : 0);
    fprintf(f, "scale=%f\n", g_renderScale);
    fclose(f);
}

static void my_glViewport(GLint x, GLint y, GLsizei w, GLsizei h) {
    if (g_renderScale > 0.05f && g_renderScale < 0.999f) {
        w = (GLsizei)((float)w * g_renderScale);
        h = (GLsizei)((float)h * g_renderScale);
    }
    if (o_glViewport) o_glViewport(x, y, w, h);
}

using eglSwapBuffers_ = EGLBoolean(*)(EGLDisplay display, EGLSurface surface);
static eglSwapBuffers_ o_eglSwapBuffers = nullptr;

static EGLBoolean f_eglSwapBuffers(EGLDisplay display, EGLSurface surface)
{
    static bool init = false;
    static EGLDisplay lastDisplay = nullptr;
    static EGLSurface lastSurface = nullptr;
    static EGLContext lastContext = nullptr;

    EGLContext currentContext = eglGetCurrentContext();
    if (currentContext == EGL_NO_CONTEXT) {
        if (o_eglSwapBuffers == nullptr) o_eglSwapBuffers = (eglSwapBuffers_)dlsym(RTLD_NEXT, "eglSwapBuffers");
        return o_eglSwapBuffers ? o_eglSwapBuffers(display, surface) : EGL_FALSE;
    }

    static int s_lastVsync = -1;
    int vsyncVal = g_vsync ? 1 : 0;
    if (s_lastVsync != vsyncVal) {
        s_lastVsync = vsyncVal;
        eglSwapInterval(display, vsyncVal);
    }

    if (currentContext != lastContext) {
        if (init) {
            std::lock_guard<std::mutex> lock(imgui_ImGuiMutex);
            ImGui_ImplOpenGL3_Shutdown();
            if (ImGui::GetCurrentContext() != nullptr) {
                ImGui::DestroyContext();
            }
            init = false;
        }
        lastContext = currentContext;
    }

    if (!init) {
        std::lock_guard<std::mutex> lock(imgui_ImGuiMutex);
        if (ImGui::GetCurrentContext() == nullptr) {
            IMGUI_CHECKVERSION();
            ImGui::CreateContext();
            ImGuiIO &io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.LogFilename = nullptr;
            io.BackendPlatformName = "mcpe_manual_hook";

            ImGui::StyleColorsDark();
            ImGuiStyle *style = &ImGui::GetStyle();
            // 毛玻璃感：半透明 + 圆角
            style->FramePadding = ImVec2(8, 6);
            style->WindowRounding = 14.0f;
            style->ChildRounding = 10.0f;
            style->FrameRounding = 8.0f;
            style->PopupRounding = 8.0f;
            style->ScrollbarRounding = 8.0f;
            style->GrabRounding = 8.0f;
            style->WindowBorderSize = 0.0f;
            style->ScaleAllSizes(2.3f);

            ImVec4* colors = style->Colors;
            colors[ImGuiCol_WindowBg]        = ImVec4(0.10f, 0.12f, 0.16f, 0.72f);
            colors[ImGuiCol_TitleBg]         = ImVec4(0.10f, 0.12f, 0.16f, 0.55f);
            colors[ImGuiCol_TitleBgActive]   = ImVec4(0.15f, 0.18f, 0.24f, 0.85f);
            colors[ImGuiCol_TitleBgCollapsed]= ImVec4(0.10f, 0.12f, 0.16f, 0.55f);
            colors[ImGuiCol_FrameBg]         = ImVec4(1.0f, 1.0f, 1.0f, 0.08f);
            colors[ImGuiCol_FrameBgHovered]  = ImVec4(1.0f, 1.0f, 1.0f, 0.14f);
            colors[ImGuiCol_FrameBgActive]   = ImVec4(1.0f, 1.0f, 1.0f, 0.20f);
            colors[ImGuiCol_Button]          = ImVec4(1.0f, 1.0f, 1.0f, 0.10f);
            colors[ImGuiCol_ButtonHovered]   = ImVec4(1.0f, 1.0f, 1.0f, 0.18f);
            colors[ImGuiCol_ButtonActive]    = ImVec4(1.0f, 1.0f, 1.0f, 0.25f);
            colors[ImGuiCol_Header]          = ImVec4(1.0f, 1.0f, 1.0f, 0.10f);
            colors[ImGuiCol_HeaderHovered]   = ImVec4(1.0f, 1.0f, 1.0f, 0.16f);
            colors[ImGuiCol_HeaderActive]    = ImVec4(1.0f, 1.0f, 1.0f, 0.20f);

            ImFontConfig fontConf;
            fontConf.FontDataOwnedByAtlas = false;
            fontConf.OversampleH = 2;
            fontConf.OversampleV = 2;
            fontConf.PixelSnapH = true;

            io.Fonts->AddFontFromMemoryTTF((void *) OPPOSans_H, (int) OPPOSans_H_size, 32.0f,
                                           &fontConf, io.Fonts->GetGlyphRangesChineseFull());
            io.Fonts->Build();
        }
        ImGui_ImplOpenGL3_Init("#version 300 es");
        init = true;
    }

    eglQuerySurface(display, surface, EGL_WIDTH, &imgui_Width);
    eglQuerySurface(display, surface, EGL_HEIGHT, &imgui_Height);

    if (imgui_Width > 0 && imgui_Height > 0) {
        std::lock_guard<std::mutex> lock(imgui_ImGuiMutex);

        ImGuiIO &io = ImGui::GetIO();
        io.DisplaySize = ImVec2((float)imgui_Width, (float)imgui_Height);
        io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);

        ImGui_ImplAndroid_UpdateDeltaTime();

        ImGui_ImplOpenGL3_NewFrame();
        ImGui::NewFrame();
        iam_update_begin_frame();

        SpineProcessAutoLoad();  // 启动时自动加载记住的 Spine

        static bool s_showMenu = false;
        static bool s_ballHover = false;
        static int s_category = 0;  // 0=Spine, 1=Mod, 2=其它
        static int s_lastCategory = 0;
        static float s_catSwitchTime = -1.0f;

        // 设置界面检测：读取本帧状态，然后重置
        bool onSettingsScreen = g_isSettingsScreen;
        g_isSettingsScreen = false;
        if (onSettingsScreen) s_showMenu = true;  // 设置界面时自动打开面板

        // 屏幕切换：检测顶层屏幕变化，触发淡入过渡（全局）
        if (g_screenChanged || (g_currentScreen && g_currentScreen != g_prevScreen)) {
            AddLog("[UI] 屏幕切换: %p -> %p（触发过渡）", g_prevScreen, g_currentScreen);
            g_prevScreen = g_currentScreen;
            g_screenChanged = false;
            g_transitionStart = ImGui::GetTime();
        }

        // 按键闪光计时递减
        float dt = ImGui::GetIO().DeltaTime;
        g_lmbFlash -= dt; if (g_lmbFlash < 0.0f) g_lmbFlash = 0.0f;
        g_rmbFlash -= dt; if (g_rmbFlash < 0.0f) g_rmbFlash = 0.0f;

        // ---- 动画 ----
        iam_ease_desc ezCubic; ezCubic.type = iam_ease_out_cubic; ezCubic.p0 = ezCubic.p1 = ezCubic.p2 = ezCubic.p3 = 0.0f;
        iam_ease_desc ezBack; ezBack.type = iam_ease_out_back; ezBack.p0 = 1.7f; ezBack.p1 = ezBack.p2 = ezBack.p3 = 0.0f;
        float menuAlpha = iam_tween_float(ImGui::GetID("##menu_alpha"), ImGui::GetID("a"),
            s_showMenu ? 1.0f : 0.0f, 0.22f, ezCubic, iam_policy_crossfade, io.DeltaTime);
        float menuScale = iam_tween_float(ImGui::GetID("##menu_scale"), ImGui::GetID("s"),
            s_showMenu ? 1.0f : 0.80f, 0.38f, ezBack, iam_policy_crossfade, io.DeltaTime);
        float ballPulse = iam_oscillate(ImGui::GetID("##ball_pulse"), 0.06f, 1.1f, iam_wave_sine, 0.0f, io.DeltaTime);
        float ballHover = iam_tween_float(ImGui::GetID("##ball_hover"), ImGui::GetID("h"),
            s_ballHover ? 1.0f : 0.0f, 0.16f, ezCubic, iam_policy_crossfade, io.DeltaTime);

        // 分类切换滑动过渡
        if (s_category != s_lastCategory) {
            s_lastCategory = s_category;
            s_catSwitchTime = (float)ImGui::GetTime();
        }
        float catT = (s_catSwitchTime >= 0.0f) ? ((float)ImGui::GetTime() - s_catSwitchTime) / 0.22f : 1.0f;
        if (catT > 1.0f) catT = 1.0f;
        float catEase = 1.0f - (1.0f - catT) * (1.0f - catT);
        float catSlide = (1.0f - catEase) * 44.0f;

        // ---------- FPS（磨砂玻璃，固定左上角）----------
        {
            ImGui::SetNextWindowPos(ImVec2(6.0f, 6.0f), ImGuiCond_Always);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f);
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
            ImGui::Begin("##fps", nullptr,
                ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing);
            DrawFrostedBg(12.0f);
            ImGui::TextColored(ImVec4(0.6f, 1.0f, 0.6f, 1.0f), "FPS: %.1f", io.Framerate);
            ImGui::End();
            ImGui::PopStyleColor();
            ImGui::PopStyleVar();
        }

        // ---------- By Bochs（右下角，始终显示，彩色渐变）----------
        {
            const char* bt = "By Bochs";
            int n = (int)strlen(bt);
            float bw = n * 11.0f;
            ImGui::SetNextWindowPos(ImVec2((float)imgui_Width - bw - 14.0f, (float)imgui_Height - 70.0f), ImGuiCond_Always);
            ImGui::Begin("##bochs", nullptr,
                ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoFocusOnAppearing);
            float baseHue = fmodf((float)ImGui::GetTime() * 0.12f, 1.0f);
            for (int i = 0; i < n; i++) {
                float t = fmodf(baseHue + (float)i / (float)n, 1.0f);
                ImVec4 c = ImColor::HSV(t, 0.85f, 1.0f).Value;
                char ch[2] = { bt[i], 0 };
                ImGui::TextColored(c, "%s", ch);
                if (i < n - 1) ImGui::SameLine(0.0f, 0.0f);
            }
            ImGui::End();
        }

        // ---------- 悬浮球（屏幕顶部居中）----------
        {
            float bs = 60.0f * (1.0f + ballPulse) * (1.0f + 0.18f * ballHover);
            ImGui::SetNextWindowPos(ImVec2((float)imgui_Width * 0.5f - bs * 0.5f, 6.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(bs, bs), ImGuiCond_Always);
            ImGui::Begin("##ball", nullptr,
                ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoBackground);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, bs * 0.5f);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.25f, 0.45f, 0.95f, 0.90f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.35f, 0.55f, 1.00f, 0.95f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.20f, 0.35f, 0.80f, 1.00f));
            if (ImGui::Button("M", ImVec2(bs - 8.0f, bs - 8.0f))) s_showMenu = !s_showMenu;
            s_ballHover = ImGui::IsItemHovered();
            if (ballHover > 0.01f) {
                ImVec2 ctr = ImVec2((float)imgui_Width * 0.5f, 6.0f + bs * 0.5f);
                float ringR = bs * 0.5f + 8.0f + 12.0f * ballHover;
                ImU32 ringCol = ImGui::GetColorU32(ImVec4(0.45f, 0.75f, 1.0f, 0.5f * ballHover));
                ImGui::GetForegroundDrawList()->AddCircle(ctr, ringR, ringCol, 48, 4.0f);
            }
            ImGui::PopStyleColor(3);
            ImGui::PopStyleVar();
            ImGui::End();
        }

        // ---------- 背景压暗（面板打开时，模拟"模糊聚焦"）----------
        if (menuAlpha > 0.005f) {
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2((float)imgui_Width, (float)imgui_Height), ImGuiCond_Always);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.32f * menuAlpha));
            ImGui::Begin("##dim", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing);
            ImGui::End();
            ImGui::PopStyleColor();
            ImGui::PopStyleVar(2);
        }

        // ---------- 居中面板（弹性缩放 + 下滑淡入）----------
        if (menuAlpha > 0.005f) {
            float pw = (float)imgui_Width * 0.92f;
            float ph = (float)imgui_Height * 0.62f;
            float scale = menuScale;
            float px = ((float)imgui_Width - pw * scale) * 0.5f;
            float py = ((float)imgui_Height - ph * scale) * 0.5f + (1.0f - menuAlpha) * 55.0f;
            ImGui::SetNextWindowPos(ImVec2(px, py), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(pw * scale, ph * scale), ImGuiCond_Always);
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, menuAlpha);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 18.0f);
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
            ImGui::Begin("MOD MENU", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove);
            DrawFrostedBg(18.0f);

            // 左侧分类
            ImGui::BeginChild("##leftcat", ImVec2(150.0f, 0.0f), true);
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2.0f);
            if (ImGui::Selectable("Spine 天空盒", s_category == 0)) s_category = 0;
            ImGui::Separator();
            if (ImGui::Selectable("Mod", s_category == 1)) s_category = 1;
            ImGui::Separator();
            if (ImGui::Selectable("其它", s_category == 2)) s_category = 2;
            ImGui::EndChild();

            ImGui::SameLine();

            // 右侧内容
            ImGui::BeginChild("##rightcontent", ImVec2(0.0f, 0.0f), true);
            ImGui::SetCursorPosX(catSlide);
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, catEase);
            if (s_category == 0) DrawSpinePanel();
            else if (s_category == 1) ModDrawUI();
            else DrawOtherPanel();
            ImGui::PopStyleVar();
            ImGui::EndChild();

            ImGui::End();
            ImGui::PopStyleColor();
            ImGui::PopStyleVar(2);
        }

        // 屏幕切换过渡动画：全屏黑幕渐隐（smoothstep）
        if (g_transitionStart >= 0.0) {
            float t = (float)(ImGui::GetTime() - g_transitionStart);
            float dur = 0.45f;
            if (t >= dur) {
                g_transitionStart = -1.0;
            } else {
                float k = t / dur;
                float alpha = 1.0f - k * k * (3.0f - 2.0f * k);
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2((float)imgui_Width, (float)imgui_Height), ImGuiCond_Always);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
                ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, alpha));
                ImGui::Begin("##fade", nullptr,
                    ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings |
                    ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing);
                ImGui::End();
                ImGui::PopStyleColor();
                ImGui::PopStyleVar(2);
            }
        }

        DrawKeyDisplay();  // 按键显示（WASD/LMB/RMB/Shift/Jump）

        applyRenderScale(imgui_Width, imgui_Height);  // 把左下角缩放区拉伸到全屏

        ImGui::Render();

        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    }

    if (o_eglSwapBuffers == nullptr) {
        o_eglSwapBuffers = (eglSwapBuffers_)dlsym(RTLD_NEXT, "eglSwapBuffers");
    }

    if (o_eglSwapBuffers != nullptr) {
        return o_eglSwapBuffers(display, surface);
    }

    return EGL_FALSE;
}


static bool s_TouchCapturedByImGui = false;

bool ImGui_HandleInput(AInputEvent *event) {
    std::lock_guard<std::mutex> lock(imgui_ImGuiMutex);
    if (ImGui::GetCurrentContext() != nullptr) {
        ImGui_ImplAndroid_HandleInputEvent(event);
        if (AInputEvent_getType(event) == AINPUT_EVENT_TYPE_MOTION) {
            int32_t action = AMotionEvent_getAction(event) & AMOTION_EVENT_ACTION_MASK;
            if (action == AMOTION_EVENT_ACTION_DOWN) {
                s_TouchCapturedByImGui = ImGui::GetIO().WantCaptureMouse;
            } else if (action == AMOTION_EVENT_ACTION_UP || action == AMOTION_EVENT_ACTION_CANCEL) {
                bool ret = s_TouchCapturedByImGui;
                s_TouchCapturedByImGui = false;
                return ret;
            }
        }
        return s_TouchCapturedByImGui;
    }
    return false;
}

void *main_thread(void *) {
    xhook_register("libminecraftpe.so", "eglSwapBuffers", (void *)f_eglSwapBuffers,
                   (void **)&o_eglSwapBuffers);
    xhook_register("libminecraftpe.so", "glViewport", (void *)my_glViewport,
                   (void **)&o_glViewport);
    xhook_register("libminecraftpe.so", "glBindFramebuffer", (void *)my_glBindFramebuffer,
                   (void **)&o_glBindFramebuffer);
    xhook_refresh(1);
    pthread_exit(nullptr);
}

void GL_Hook_Init() {
    pthread_t t;
    pthread_create(&t, nullptr, main_thread, nullptr);
}
