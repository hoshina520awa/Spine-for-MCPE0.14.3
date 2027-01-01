#include "MusicPlayer.h"
#include "main.h"
#include <jni.h>
#include <dirent.h>
#include <sys/stat.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <string>
#include <vector>
#include <algorithm>
#include <cmath>
#include "imgui.h"

extern int imgui_Width;
extern int imgui_Height;

// 前向声明（JNI 函数里会用到）
static bool g_loop = true;
static bool g_playing = false;

// ============ JNI MediaPlayer ============
static jobject g_mp = nullptr;
static jclass g_mpCls = nullptr;
static jmethodID g_mCtor = nullptr, g_mSetDataSource = nullptr, g_mPrepare = nullptr,
    g_mStart = nullptr, g_mPause = nullptr, g_mStop = nullptr, g_mSeekTo = nullptr,
    g_mSetLooping = nullptr, g_mGetDuration = nullptr, g_mGetCurPos = nullptr,
    g_mIsPlaying = nullptr, g_mRelease = nullptr, g_mReset = nullptr;

static JNIEnv* mpenv() { return Main::currentEnv(); }

static void mpEnsureClass() {
    if (g_mpCls) return;
    JNIEnv* env = mpenv();
    jclass cls = env->FindClass("android/media/MediaPlayer");
    if (!cls) return;
    g_mpCls = (jclass)env->NewGlobalRef(cls);
    g_mCtor = env->GetMethodID(g_mpCls, "<init>", "()V");
    g_mSetDataSource = env->GetMethodID(g_mpCls, "setDataSource", "(Ljava/lang/String;)V");
    g_mPrepare = env->GetMethodID(g_mpCls, "prepare", "()V");
    g_mStart = env->GetMethodID(g_mpCls, "start", "()V");
    g_mPause = env->GetMethodID(g_mpCls, "pause", "()V");
    g_mStop = env->GetMethodID(g_mpCls, "stop", "()V");
    g_mSeekTo = env->GetMethodID(g_mpCls, "seekTo", "(I)V");
    g_mSetLooping = env->GetMethodID(g_mpCls, "setLooping", "(Z)V");
    g_mGetDuration = env->GetMethodID(g_mpCls, "getDuration", "()I");
    g_mGetCurPos = env->GetMethodID(g_mpCls, "getCurrentPosition", "()I");
    g_mIsPlaying = env->GetMethodID(g_mpCls, "isPlaying", "()Z");
    g_mRelease = env->GetMethodID(g_mpCls, "release", "()V");
    g_mReset = env->GetMethodID(g_mpCls, "reset", "()V");
}

static void mpRelease() {
    if (!g_mp) return;
    JNIEnv* env = mpenv();
    env->CallVoidMethod(g_mp, g_mRelease);
    env->DeleteGlobalRef(g_mp);
    g_mp = nullptr;
}

static void mpPlayFile(const std::string& path) {
    JNIEnv* env = mpenv();
    mpEnsureClass();
    if (!g_mpCls || !g_mCtor) return;
    mpRelease();
    jobject obj = env->NewObject(g_mpCls, g_mCtor);
    if (!obj) return;
    g_mp = env->NewGlobalRef(obj);
    env->DeleteLocalRef(obj);
    jstring jpath = env->NewStringUTF(path.c_str());
    env->CallVoidMethod(g_mp, g_mSetDataSource, jpath);
    env->DeleteLocalRef(jpath);
    if (env->ExceptionCheck()) { env->ExceptionClear(); mpRelease(); return; }
    env->CallVoidMethod(g_mp, g_mPrepare);
    if (env->ExceptionCheck()) { env->ExceptionClear(); mpRelease(); return; }
    env->CallVoidMethod(g_mp, g_mSetLooping, g_loop ? JNI_TRUE : JNI_FALSE);
    env->CallVoidMethod(g_mp, g_mStart);
    g_playing = true;
}

static void mpPause() {
    if (!g_mp) return;
    JNIEnv* env = mpenv();
    env->CallVoidMethod(g_mp, g_mPause);
    g_playing = false;
}

static void mpResume() {
    if (!g_mp) return;
    JNIEnv* env = mpenv();
    env->CallVoidMethod(g_mp, g_mStart);
    g_playing = true;
}

static void mpSeekTo(int ms) {
    if (!g_mp) return;
    JNIEnv* env = mpenv();
    env->CallVoidMethod(g_mp, g_mSeekTo, ms);
}

static void mpSetLooping(bool loop) {
    if (!g_mp) return;
    JNIEnv* env = mpenv();
    env->CallVoidMethod(g_mp, g_mSetLooping, loop ? JNI_TRUE : JNI_FALSE);
}

static int mpGetDuration() {
    if (!g_mp) return 0;
    JNIEnv* env = mpenv();
    return env->CallIntMethod(g_mp, g_mGetDuration);
}

static int mpGetPosition() {
    if (!g_mp) return 0;
    JNIEnv* env = mpenv();
    return env->CallIntMethod(g_mp, g_mGetCurPos);
}

static bool mpIsPlaying() {
    if (!g_mp) return false;
    JNIEnv* env = mpenv();
    return env->CallBooleanMethod(g_mp, g_mIsPlaying) == JNI_TRUE;
}

// ============ 状态 ============
static std::string g_curFolder = "/storage/emulated/0/Music";
static std::vector<std::string> g_files;   // 音乐文件（文件名）
static std::vector<std::string> g_dirs;    // 子文件夹
static int g_curIndex = -1;

// 小窗（比例 0~1，分辨率无关）
static float g_winX = 0.66f, g_winY = 0.02f, g_winW = 0.32f, g_winH = 0.30f;
static bool g_minimized = false;
static float g_dockY = 0.3f;   // 吸附条的垂直位置（比例）

static float g_titleScroll = 0.0f;
static double g_lastPosTime = 0.0;

// ============ 文件浏览 ============
static bool isMusicFile(const char* name) {
    const char* ext = strrchr(name, '.');
    if (!ext) return false;
    ext++;
    return !strcasecmp(ext, "mp3") || !strcasecmp(ext, "wav") || !strcasecmp(ext, "ogg")
        || !strcasecmp(ext, "flac") || !strcasecmp(ext, "m4a") || !strcasecmp(ext, "aac")
        || !strcasecmp(ext, "opus") || !strcasecmp(ext, "wma") || !strcasecmp(ext, "mid");
}

static void musicRefresh() {
    g_files.clear();
    g_dirs.clear();
    DIR* d = opendir(g_curFolder.c_str());
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        std::string full = g_curFolder + "/" + e->d_name;
        struct stat st;
        if (stat(full.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) g_dirs.push_back(e->d_name);
        else if (isMusicFile(e->d_name)) g_files.push_back(e->d_name);
    }
    closedir(d);
    std::sort(g_files.begin(), g_files.end());
    std::sort(g_dirs.begin(), g_dirs.end());
}

// ============ 配置 ============
static const char* kMusicCfg = "/storage/emulated/0/games/com.mojang/music_config.txt";
static void musicLoadCfg() {
    FILE* f = fopen(kMusicCfg, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (strncmp(line, "folder=", 7) == 0) g_curFolder = line + 7;
        else if (strncmp(line, "loop=", 5) == 0) g_loop = (atoi(line + 5) != 0);
        else if (strncmp(line, "wx=", 3) == 0) g_winX = (float)atof(line + 3);
        else if (strncmp(line, "wy=", 3) == 0) g_winY = (float)atof(line + 3);
        else if (strncmp(line, "ww=", 3) == 0) g_winW = (float)atof(line + 3);
        else if (strncmp(line, "wh=", 3) == 0) g_winH = (float)atof(line + 3);
        else if (strncmp(line, "min=", 4) == 0) g_minimized = (atoi(line + 4) != 0);
        else if (strncmp(line, "dy=", 3) == 0) g_dockY = (float)atof(line + 3);
    }
    fclose(f);
}
static void musicSaveCfg() {
    FILE* f = fopen(kMusicCfg, "w");
    if (!f) return;
    fprintf(f, "folder=%s\nloop=%d\nwx=%f\nwy=%f\nww=%f\nwh=%f\nmin=%d\ndy=%f\n",
        g_curFolder.c_str(), g_loop ? 1 : 0, g_winX, g_winY, g_winW, g_winH,
        g_minimized ? 1 : 0, g_dockY);
    fclose(f);
}

void MusicLoadConfig() { musicLoadCfg(); musicRefresh(); }
void MusicSaveConfig() { musicSaveCfg(); }
void MusicRelease() { mpRelease(); }

// ============ 播放控制 ============
static void playIndex(int idx) {
    if (idx < 0 || idx >= (int)g_files.size()) return;
    g_curIndex = idx;
    std::string full = g_curFolder + "/" + g_files[idx];
    mpPlayFile(full);
    g_titleScroll = 0.0f;
    musicSaveCfg();
}

static void playNext() {
    if (g_files.empty()) return;
    int n = (g_curIndex + 1) % (int)g_files.size();
    playIndex(n);
}
static void playPrev() {
    if (g_files.empty()) return;
    int n = (g_curIndex - 1 + (int)g_files.size()) % (int)g_files.size();
    playIndex(n);
}

// 时间格式化 mm:ss
static void fmtTime(int ms, char* out) {
    int s = ms / 1000;
    int m = s / 60;
    s %= 60;
    sprintf(out, "%d:%02d", m, s);
}

// ============ 选项卡面板 ============
void MusicDrawPanel() {
    static bool s_inited = false;
    if (!s_inited) { s_inited = true; musicRefresh(); }

    ImGui::TextColored(ImVec4(0.5f, 0.9f, 1.0f, 1.0f), "音乐播放器");
    ImGui::Separator();

    // 当前文件夹
    ImGui::Text("文件夹: %s", g_curFolder.c_str());
    if (ImGui::Button("上一级")) {
        size_t p = g_curFolder.find_last_of('/');
        if (p != std::string::npos && p > 0) {
            g_curFolder = g_curFolder.substr(0, p);
            musicRefresh();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("刷新")) { musicRefresh(); }
    ImGui::Separator();

    // 列表
    ImGui::BeginChild("##musiclist", ImVec2(0, -80), true);
    // 子文件夹
    for (size_t i = 0; i < g_dirs.size(); i++) {
        std::string label = "[D] " + g_dirs[i];
        if (ImGui::Selectable(label.c_str(), false)) {
            g_curFolder = g_curFolder + "/" + g_dirs[i];
            musicRefresh();
        }
    }
    // 音乐文件
    for (size_t i = 0; i < g_files.size(); i++) {
        bool cur = ((int)i == g_curIndex);
        std::string label = (cur ? "> " : "  ") + g_files[i];
        if (ImGui::Selectable(label.c_str(), cur)) {
            playIndex((int)i);
        }
    }
    if (g_files.empty() && g_dirs.empty()) {
        ImGui::TextColored(ImVec4(0.6f, 0.6f, 0.6f, 1.0f), "（空文件夹，或路径不存在）");
    }
    ImGui::EndChild();

    // 循环开关 + 小窗大小
    bool loopChanged = ImGui::Checkbox("循环播放", &g_loop);
    if (loopChanged) { mpSetLooping(g_loop); musicSaveCfg(); }
    bool sizeChanged = false;
    sizeChanged |= ImGui::SliderFloat("小窗宽度", &g_winW, 0.18f, 0.9f, "%.2f");
    sizeChanged |= ImGui::SliderFloat("小窗高度", &g_winH, 0.16f, 0.6f, "%.2f");
    if (sizeChanged) musicSaveCfg();
}

// ============ 小窗播放器 ============
static void clampWin(float& x, float& y, float& w, float& h, float sx, float sy) {
    if (w < 180.0f) w = 180.0f;
    if (h < 80.0f) h = 80.0f;
    if (w > sx) w = sx;
    if (h > sy) h = sy;
    if (x < 0.0f) x = 0.0f;
    if (y < 0.0f) y = 0.0f;
    if (x + w > sx) x = sx - w;
    if (y + h > sy) y = sy - h;
}

void MusicDrawPlayer(float dt) {
    if (g_curIndex < 0 || g_curIndex >= (int)g_files.size()) return;

    float sx = (float)imgui_Width, sy = (float)imgui_Height;
    if (sx <= 0 || sy <= 0) return;
    float px = g_winX * sx, py = g_winY * sy, pw = g_winW * sx, ph = g_winH * sy;
    clampWin(px, py, pw, ph, sx, sy);
    g_winX = px / sx; g_winY = py / sy; g_winW = pw / sx; g_winH = ph / sy;

    const std::string& title = g_files[g_curIndex];

    // ===== 最小化（吸附条）=====
    if (g_minimized) {
        float barW = 170.0f, barH = 28.0f;
        float bx = 0.0f;              // 贴左边缘
        float by = g_dockY * sy;
        if (by < 0.0f) by = 0.0f;
        if (by + barH > sy) by = sy - barH;
        // 拖动吸附条
        static bool s_dragMin = false;
        ImVec2 mp = ImGui::GetMousePos();
        if (s_dragMin) {
            ImVec2 d = ImGui::GetIO().MouseDelta;
            by += d.y;
            if (by < 0.0f) by = 0.0f;
            if (by + barH > sy) by = sy - barH;
            g_dockY = by / sy;
            if (!ImGui::IsMouseDown(0)) { s_dragMin = false; musicSaveCfg(); }
        } else if (ImGui::IsMouseHoveringRect(ImVec2(bx, by), ImVec2(bx + barW, by + barH)) && ImGui::IsMouseDown(0)) {
            s_dragMin = true;
        }
        ImGui::SetNextWindowPos(ImVec2(bx, by), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(barW, barH), ImGuiCond_Always);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
        ImGui::Begin("##musicmin", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar |
            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize);
        ImGui::TextColored(ImVec4(0.5f, 0.9f, 1.0f, 1.0f), "Music");
        ImGui::SameLine();
        // 滚动标题
        float avail = barW - 70.0f;
        ImVec2 ts = ImGui::CalcTextSize(title.c_str());
        ImGui::PushClipRect(ImVec2(bx + 22, by), ImVec2(bx + 22 + avail, by + barH), true);
        float off = 22.0f - fmodf(g_titleScroll, ts.x + 40.0f);
        ImGui::SetCursorPosX(off);
        ImGui::TextUnformatted(title.c_str());
        ImGui::PopClipRect();
        ImGui::SameLine();
        if (ImGui::SmallButton("[]")) { g_minimized = false; musicSaveCfg(); }
        ImGui::End();
        ImGui::PopStyleVar();
        return;
    }

    // ===== 拖动（标题栏）=====
    static bool s_drag = false;
    {
        ImVec2 mp = ImGui::GetMousePos();
        ImVec2 tpmin(px, py), tpmax(px + pw, py + 26.0f);
        if (s_drag) {
            ImVec2 d = ImGui::GetIO().MouseDelta;
            px += d.x; py += d.y;
            clampWin(px, py, pw, ph, sx, sy);
            g_winX = px / sx; g_winY = py / sy;
            if (!ImGui::IsMouseDown(0)) { s_drag = false; musicSaveCfg(); }
        } else if (ImGui::IsMouseHoveringRect(tpmin, tpmax) && ImGui::IsMouseDown(0)) {
            s_drag = true;
        }
    }
    // ===== 缩放（右下角）=====
    static bool s_resize = false;
    {
        ImVec2 mp = ImGui::GetMousePos();
        ImVec2 cmin(px + pw - 16.0f, py + ph - 16.0f), cmax(px + pw, py + ph);
        if (s_resize) {
            ImVec2 d = ImGui::GetIO().MouseDelta;
            pw += d.x; ph += d.y;
            clampWin(px, py, pw, ph, sx, sy);
            g_winW = pw / sx; g_winH = ph / sy;
            if (!ImGui::IsMouseDown(0)) { s_resize = false; musicSaveCfg(); }
        } else if (ImGui::IsMouseHoveringRect(cmin, cmax) && ImGui::IsMouseDown(0)) {
            s_resize = true;
        }
    }

    ImGui::SetNextWindowPos(ImVec2(px, py), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(pw, ph), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
    ImGui::Begin("##musicwin", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize);

    // 标题栏
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.2f, 0.25f, 0.6f));
    if (ImGui::Button("_")) { g_minimized = true; musicSaveCfg(); }
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.7f, 0.9f, 1.0f, 1.0f), "%s", title.c_str());
    ImGui::Separator();

    // 播放/暂停 + 上一首/下一首 + 循环
    bool playing = mpIsPlaying();
    if (ImGui::Button(playing ? "||" : ">")) { if (playing) mpPause(); else mpResume(); }
    ImGui::SameLine();
    if (ImGui::Button("<<")) playPrev();
    ImGui::SameLine();
    if (ImGui::Button(">>")) playNext();
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, g_loop ? ImVec4(0.3f, 0.6f, 0.3f, 0.7f) : ImVec4(0.2f, 0.2f, 0.2f, 0.5f));
    if (ImGui::Button("Loop")) { g_loop = !g_loop; mpSetLooping(g_loop); musicSaveCfg(); }
    ImGui::PopStyleColor();

    // 进度条（可拖动 seek）
    int dur = mpGetDuration();
    int pos = mpGetPosition();
    char t1[16], t2[16];
    fmtTime(pos, t1); fmtTime(dur, t2);
    ImGui::Text("%s / %s", t1, t2);
    float prog = (dur > 0) ? (float)pos / (float)dur : 0.0f;
    if (ImGui::SliderFloat("##prog", &prog, 0.0f, 1.0f, "")) {
        mpSeekTo((int)(prog * dur));
    }
    ImGui::Text("列表: %d/%d", g_curIndex + 1, (int)g_files.size());

    ImGui::End();
    ImGui::PopStyleVar();

    // 标题滚动速度
    g_titleScroll += dt * 26.0f;
}
