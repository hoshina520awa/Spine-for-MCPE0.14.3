#include "SpineMain.h"
#include "main.h"
#include <spine/spine.h>
#include <spine/SkeletonRenderer.h>
#include <spine/SkeletonBinary.h>
#include <spine/SkeletonJson.h>
#include <spine/Extension.h>
#include <spine/AnimationStateData.h>
#include <Includes/stb_image.h>
#include <GLES2/gl2.h>
#include <dirent.h>
#include <sys/stat.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <cstdint>
#include <ctime>
#include <time.h>
#include <algorithm>
#include <dlfcn.h>

using namespace spine;

// =====================================================================
// 全局状态
// =====================================================================
static Skeleton*             g_skeleton     = nullptr;
static AnimationState*       g_state        = nullptr;
static SkeletonRenderer*     g_renderer     = nullptr;
static SkeletonData*         g_skeletonData = nullptr;
static AnimationStateData*   g_stateData    = nullptr;
static Atlas*                g_atlas        = nullptr;

static std::string g_CurrentSpineBasePath;
static std::string g_spineFolder;
static std::string g_animName;

bool  g_spineEnabled   = true;
bool  g_replaceSkybox  = false;
float g_spineScaleMul  = 1.0f;
float g_spineOffsetX   = 0.0f;
float g_spineOffsetY   = 0.0f;
bool  g_spineFullscreen = false;


// =====================================================================
// 默认内存扩展（Spine 运行时要求应用提供）
// =====================================================================
namespace spine {
    SpineExtension* getDefaultExtension() {
        static DefaultSpineExtension* extension = new DefaultSpineExtension();
        return extension;
    }
}

// =====================================================================
// 贴图加载器：从所选文件夹读取 PNG，创建 GL 纹理
// =====================================================================
class MyTextureLoader : public TextureLoader {
public:
    void load(AtlasPage& page, const String& path) override {
        // path 已经是完整绝对路径（Atlas 已用 .atlas 所在目录拼好），直接用
        std::string fullPath = path.buffer();

        FILE* file = fopen(fullPath.c_str(), "rb");
        if (!file) {
            AddLog("[Spine] 打不开贴图: %s (errno=%d)", fullPath.c_str(), errno);
            return;
        }
        fseek(file, 0, SEEK_END);
        long len = ftell(file);
        fseek(file, 0, SEEK_SET);
        if (len <= 0) { fclose(file); return; }
        void* data = malloc((size_t)len);
        if (!data) { fclose(file); return; }
        fread(data, 1, (size_t)len, file);
        fclose(file);

        int w = 0, h = 0, ch = 0;
        unsigned char* pixels = stbi_load_from_memory((unsigned char*)data, (int)len, &w, &h, &ch, 4);
        free(data);
        if (!pixels) {
            AddLog("[Spine] 解码贴图失败: %s", fullPath.c_str());
            return;
        }

        GLuint tex = 0;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        stbi_image_free(pixels);

        page.texture = (void*)(intptr_t)tex;
        AddLog("[Spine] 贴图加载成功: %s (%dx%d, id=%u)", fullPath.c_str(), w, h, tex);
    }

    void unload(void* texture) override {
        GLuint id = (GLuint)(intptr_t)texture;
        if (id) glDeleteTextures(1, &id);
    }
};

// =====================================================================
// 小工具
// =====================================================================
static bool hasExt(const std::string& s, const char* ext) {
    size_t n = s.size();
    size_t m = strlen(ext);
    if (n < m) return false;
    for (size_t i = 0; i < m; i++) {
        char c = s[n - m + i];
        if (c >= 'A' && c <= 'Z') c += 32;
        if (c != ext[i]) return false;
    }
    return true;
}

bool SpineListSubdirs(const std::string& path, std::vector<std::string>& out) {
    out.clear();
    DIR* dir = opendir(path.c_str());
    if (!dir) return false;
    struct dirent* e;
    while ((e = readdir(dir)) != nullptr) {
        std::string name = e->d_name;
        if (name == "." || name == "..") continue;
        if (name.empty() || name[0] == '.') continue; // 跳过隐藏目录
        std::string full = path;
        if (!full.empty() && full.back() != '/') full += '/';
        full += name;
        struct stat st;
        if (stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            out.push_back(full);
        }
    }
    closedir(dir);
    std::sort(out.begin(), out.end());
    return true;
}

bool SpineFolderHasSpine(const std::string& folder) {
    DIR* dir = opendir(folder.c_str());
    if (!dir) return false;
    bool hasSkel = false, hasAtlas = false;
    struct dirent* e;
    while ((e = readdir(dir)) != nullptr) {
        std::string name = e->d_name;
        if (name == "." || name == "..") continue;
        std::string full = folder + "/" + name;
        struct stat st;
        if (stat(full.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
        if (hasExt(name, ".skel") || hasExt(name, ".json")) hasSkel = true;
        if (hasExt(name, ".atlas")) hasAtlas = true;
    }
    closedir(dir);
    return hasSkel && hasAtlas;
}

// 在文件夹中找骨架文件和图集文件
static std::string g_skelPath;
static std::string g_atlasPath;
static bool findSpineFiles(const std::string& folder) {
    g_skelPath.clear();
    g_atlasPath.clear();
    DIR* dir = opendir(folder.c_str());
    if (!dir) return false;
    std::string skelJson; // json 作为兜底
    struct dirent* e;
    while ((e = readdir(dir)) != nullptr) {
        std::string name = e->d_name;
        if (name == "." || name == "..") continue;
        std::string full = folder + "/" + name;
        struct stat st;
        if (stat(full.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
        if (hasExt(name, ".skel")) {
            g_skelPath = full;
        } else if (hasExt(name, ".json") && g_skelPath.empty()) {
            skelJson = full;
        }
        if (g_atlasPath.empty() && hasExt(name, ".atlas")) g_atlasPath = full;
    }
    closedir(dir);
    if (g_skelPath.empty()) g_skelPath = skelJson;
    return !g_skelPath.empty() && !g_atlasPath.empty();
}

// =====================================================================
// 加载 / 释放
// =====================================================================
static void cleanupSpine() {
    if (g_state)        { delete g_state;        g_state = nullptr; }
    if (g_stateData)    { delete g_stateData;    g_stateData = nullptr; }
    if (g_skeleton)     { delete g_skeleton;     g_skeleton = nullptr; }
    if (g_renderer)     { delete g_renderer;     g_renderer = nullptr; }
    if (g_skeletonData) { delete g_skeletonData; g_skeletonData = nullptr; }
    if (g_atlas)        { delete g_atlas;        g_atlas = nullptr; }
}

void SpineUnload() {
    cleanupSpine();
    g_spineFolder.clear();
    g_animName.clear();
}

bool SpineLoadFromFolder(const std::string& folder) {
    AddLog("===== 开始加载 Spine 文件夹: %s =====", folder.c_str());
    cleanupSpine();

    g_CurrentSpineBasePath = folder;
    if (!g_CurrentSpineBasePath.empty() && g_CurrentSpineBasePath.back() != '/')
        g_CurrentSpineBasePath += '/';

    if (!findSpineFiles(folder)) {
        AddLog("[错误] 文件夹里没找到 .skel/.json 或 .atlas");
        return false;
    }
    AddLog("[Spine] atlas    = %s", g_atlasPath.c_str());
    AddLog("[Spine] skeleton = %s", g_skelPath.c_str());

    g_atlas = new Atlas(String(g_atlasPath.c_str()), new MyTextureLoader());
    if (g_atlas->getPages().size() == 0) {
        AddLog("[错误] Atlas 没有加载到任何贴图页（检查 .atlas 里的贴图路径）");
        cleanupSpine();
        return false;
    }

    bool isJson = hasExt(g_skelPath, ".json");
    if (isJson) {
        SkeletonJson json(g_atlas);
        g_skeletonData = json.readSkeletonDataFile(String(g_skelPath.c_str()));
        if (!g_skeletonData)
            AddLog("[错误] JSON 解析失败: %s", json.getError().buffer());
    } else {
        FILE* f = fopen(g_skelPath.c_str(), "rb");
        if (!f) {
            AddLog("[错误] 打开 skel 失败: %s", g_skelPath.c_str());
            cleanupSpine();
            return false;
        }
        fseek(f, 0, SEEK_END);
        long len = ftell(f);
        fseek(f, 0, SEEK_SET);
        void* buf = malloc((size_t)len);
        fread(buf, 1, (size_t)len, f);
        fclose(f);
        SkeletonBinary binary(g_atlas);
        g_skeletonData = binary.readSkeletonData((const unsigned char*)buf, (int)len);
        free(buf);
        if (!g_skeletonData)
            AddLog("[错误] skel 解析失败: %s", binary.getError().buffer());
    }

    if (!g_skeletonData) {
        AddLog("[错误] 骨骼数据解析失败（版本不兼容？）");
        cleanupSpine();
        return false;
    }

    g_skeleton = new Skeleton(g_skeletonData);
    g_stateData = new AnimationStateData(g_skeletonData);
    g_state = new AnimationState(g_stateData);
    g_renderer = new SkeletonRenderer();

    // 选动画：优先常见名字，否则第一个
    g_animName.clear();
    Vector<Animation*>& anims = g_skeletonData->getAnimations();
    AddLog("[Spine] 动画列表 (%d 个):", (int)anims.size());
    for (size_t i = 0; i < anims.size(); i++) {
        AddLog("   - %s", anims[i]->getName().buffer());
    }
    if (anims.size() > 0) {
        static const char* preferred[] = {"animation", "idle", "Idle", "stand", "Stand", "default"};
        for (size_t i = 0; i < anims.size(); i++) {
            const char* n = anims[i]->getName().buffer();
            for (size_t k = 0; k < sizeof(preferred) / sizeof(preferred[0]); k++) {
                if (strcmp(n, preferred[k]) == 0) { g_animName = n; break; }
            }
            if (!g_animName.empty()) break;
        }
        if (g_animName.empty()) g_animName = anims[0]->getName().buffer();
        g_state->setAnimation(0, String(g_animName.c_str()), true);
        AddLog("[Spine] 播放动画: %s", g_animName.c_str());
    }

    g_skeleton->setScaleX(1.0f);
    g_skeleton->setScaleY(1.0f);
    g_skeleton->setX(0);
    g_skeleton->setY(0);

    g_spineFolder = folder;
    AddLog("===== Spine 加载完成 =====");
    return true;
}

bool SpineIsLoaded()          { return g_skeleton != nullptr; }
const std::string& SpineLoadedFolder() { return g_spineFolder; }
const std::string& SpineAnimName()     { return g_animName; }

std::vector<std::string> SpineGetAnimations() {
    std::vector<std::string> out;
    if (!g_skeletonData) return out;
    Vector<Animation*>& anims = g_skeletonData->getAnimations();
    for (size_t i = 0; i < anims.size(); i++) {
        out.push_back(anims[i]->getName().buffer());
    }
    return out;
}

void SpineSetAnimation(const std::string& name) {
    if (!g_state || !g_skeletonData) return;
    g_animName = name;
    g_state->setAnimation(0, String(name.c_str()), true);
    AddLog("[Spine] 切换动画: %s", name.c_str());
}

// =====================================================================
// 配置持久化 / 自动加载
// =====================================================================
static const char* kConfigPath = "/storage/emulated/0/games/com.mojang/spine_config.txt";
static std::string g_pendingAutoLoad;  // 启动时要自动加载的文件夹
static std::string g_configAnimName;   // 配置里保存的动画名

void SpineLoadConfig() {
    FILE* f = fopen(kConfigPath, "r");
    if (!f) return;
    char line[1024];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        const char* key = line;
        const char* val = eq + 1;
        if (strcmp(key, "spine_folder") == 0) { g_spineFolder = val; g_pendingAutoLoad = val; }
        else if (strcmp(key, "spine_enabled") == 0) g_spineEnabled = (atoi(val) != 0);
        else if (strcmp(key, "replace_skybox") == 0) g_replaceSkybox = (atoi(val) != 0);
        else if (strcmp(key, "scale_mul") == 0) g_spineScaleMul = (float)atof(val);
        else if (strcmp(key, "offset_x") == 0) g_spineOffsetX = (float)atof(val);
        else if (strcmp(key, "offset_y") == 0) g_spineOffsetY = (float)atof(val);
        else if (strcmp(key, "fullscreen") == 0) g_spineFullscreen = (atoi(val) != 0);
        else if (strcmp(key, "anim_name") == 0) g_configAnimName = val;
    }
    fclose(f);
    AddLog("[Spine] 配置已加载: folder=%s fullscreen=%d", g_spineFolder.c_str(), g_spineFullscreen);
}

void SpineSaveConfig() {
    FILE* f = fopen(kConfigPath, "w");
    if (!f) { AddLog("[Spine] 保存配置失败"); return; }
    fprintf(f, "spine_folder=%s\n", g_spineFolder.c_str());
    fprintf(f, "spine_enabled=%d\n", g_spineEnabled ? 1 : 0);
    fprintf(f, "replace_skybox=%d\n", g_replaceSkybox ? 1 : 0);
    fprintf(f, "scale_mul=%f\n", g_spineScaleMul);
    fprintf(f, "offset_x=%f\n", g_spineOffsetX);
    fprintf(f, "offset_y=%f\n", g_spineOffsetY);
    fprintf(f, "fullscreen=%d\n", g_spineFullscreen ? 1 : 0);
    fprintf(f, "anim_name=%s\n", g_animName.c_str());
    fclose(f);
    AddLog("[Spine] 配置已保存");
}

void SpineProcessAutoLoad() {
    if (g_pendingAutoLoad.empty()) return;
    std::string folder = g_pendingAutoLoad;
    g_pendingAutoLoad.clear();
    if (SpineLoadFromFolder(folder)) {
        if (!g_configAnimName.empty()) {
            SpineSetAnimation(g_configAnimName);
        }
    }
}

// =====================================================================
// GLES2 渲染
// =====================================================================
static GLuint g_program = 0;
static GLint  g_u_mvp = -1;
static GLint  g_u_tex = -1;
static GLint  g_a_pos = -1;
static GLint  g_a_uv  = -1;
static GLint  g_a_col = -1;
static std::vector<unsigned char> g_colorBuf;
static GLuint g_vbo = 0;
static GLuint g_ebo = 0;

static GLuint compileShader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        AddLog("[Spine] shader 编译失败: %s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static void SpineInitGL() {
    if (g_program) return;
    const char* vs =
        "attribute vec2 a_position;\n"
        "attribute vec2 a_uv;\n"
        "attribute vec4 a_color;\n"
        "uniform mat4 u_mvp;\n"
        "varying vec2 v_uv;\n"
        "varying vec4 v_color;\n"
        "void main() {\n"
        "  gl_Position = u_mvp * vec4(a_position, 0.0, 1.0);\n"
        "  v_uv = a_uv;\n"
        "  v_color = a_color;\n"
        "}\n";
    const char* fs =
        "precision mediump float;\n"
        "varying vec2 v_uv;\n"
        "varying vec4 v_color;\n"
        "uniform sampler2D u_tex;\n"
        "void main() {\n"
        "  gl_FragColor = texture2D(u_tex, v_uv) * v_color;\n"
        "}\n";

    GLuint v = compileShader(GL_VERTEX_SHADER, vs);
    GLuint f = compileShader(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return;

    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glBindAttribLocation(p, 0, "a_position");
    glBindAttribLocation(p, 1, "a_uv");
    glBindAttribLocation(p, 2, "a_color");
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetProgramInfoLog(p, sizeof(log), nullptr, log);
        AddLog("[Spine] program 链接失败: %s", log);
        glDeleteProgram(p);
        glDeleteShader(v);
        glDeleteShader(f);
        return;
    }
    glDeleteShader(v);
    glDeleteShader(f);
    g_program = p;
    g_u_mvp = glGetUniformLocation(p, "u_mvp");
    g_u_tex = glGetUniformLocation(p, "u_tex");
    g_a_pos = glGetAttribLocation(p, "a_position");
    g_a_uv  = glGetAttribLocation(p, "a_uv");
    g_a_col = glGetAttribLocation(p, "a_color");
    AddLog("[Spine] GL 程序创建成功");
}

static void drawSpineCommands(int W, int H, float alphaMul) {
    RenderCommand* cmd = g_renderer->render(*g_skeleton);
    if (!cmd) return;

    float ortho[16] = {
        2.0f / W, 0.0f,       0.0f, 0.0f,
        0.0f,     2.0f / H,   0.0f, 0.0f,
        0.0f,     0.0f,      -1.0f, 0.0f,
       -1.0f,    -1.0f,       0.98f, 1.0f
    };

    glUseProgram(g_program);
    glUniformMatrix4fv(g_u_mvp, 1, GL_FALSE, ortho);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(g_u_tex, 0);

    if (!g_vbo) glGenBuffers(1, &g_vbo);
    if (!g_ebo) glGenBuffers(1, &g_ebo);

    glEnableVertexAttribArray((GLuint)g_a_pos);
    glEnableVertexAttribArray((GLuint)g_a_uv);
    glEnableVertexAttribArray((GLuint)g_a_col);

    for (RenderCommand* c = cmd; c; c = c->next) {
        if (!c || c->numVertices <= 0 || c->numIndices <= 0) continue;

        // 颜色 ARGB -> RGBA 字节
        g_colorBuf.resize((size_t)c->numVertices * 4);
        for (int i = 0; i < c->numVertices; i++) {
            uint32_t col = c->colors[i];
            g_colorBuf[(size_t)i * 4 + 0] = (unsigned char)((col >> 16) & 0xff);
            g_colorBuf[(size_t)i * 4 + 1] = (unsigned char)((col >> 8) & 0xff);
            g_colorBuf[(size_t)i * 4 + 2] = (unsigned char)(col & 0xff);
            g_colorBuf[(size_t)i * 4 + 3] = (unsigned char)(((col >> 24) & 0xff) * alphaMul);
        }

        size_t posBytes = (size_t)c->numVertices * 2 * sizeof(float);
        size_t uvBytes  = (size_t)c->numVertices * 2 * sizeof(float);
        size_t colBytes = (size_t)c->numVertices * 4;
        size_t idxBytes = (size_t)c->numIndices * sizeof(uint16_t);

        glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(posBytes + uvBytes + colBytes), nullptr, GL_STREAM_DRAW);
        glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)posBytes, c->positions);
        glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)posBytes, (GLsizeiptr)uvBytes, c->uvs);
        glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)(posBytes + uvBytes), (GLsizeiptr)colBytes, g_colorBuf.data());

        glVertexAttribPointer((GLuint)g_a_pos, 2, GL_FLOAT, GL_FALSE, 0, (void*)0);
        glVertexAttribPointer((GLuint)g_a_uv,  2, GL_FLOAT, GL_FALSE, 0, (void*)posBytes);
        glVertexAttribPointer((GLuint)g_a_col, 4, GL_UNSIGNED_BYTE, GL_TRUE, 0, (void*)(posBytes + uvBytes));

        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)idxBytes, c->indices, GL_STREAM_DRAW);

        switch (c->blendMode) {
            case BlendMode_Additive: glBlendFunc(GL_SRC_ALPHA, GL_ONE); break;
            case BlendMode_Multiply: glBlendFunc(GL_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA); break;
            case BlendMode_Screen:   glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_COLOR); break;
            case BlendMode_Normal:
            default:                 glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); break;
        }

        glBindTexture(GL_TEXTURE_2D, (GLuint)(intptr_t)c->texture);
        glDrawElements(GL_TRIANGLES, c->numIndices, GL_UNSIGNED_SHORT, (void*)0);
    }

    glDisableVertexAttribArray((GLuint)g_a_pos);
    glDisableVertexAttribArray((GLuint)g_a_uv);
    glDisableVertexAttribArray((GLuint)g_a_col);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
}

void SpineRender(int W, int H, float delta) {
    if (!g_skeleton || !g_state || !g_renderer || !g_skeletonData) return;
    if (W <= 0 || H <= 0) return;
    SpineInitGL();
    if (!g_program) return;

    // 更新动画到当前时间
    g_state->update(delta);
    g_state->apply(*g_skeleton);
    g_skeleton->updateWorldTransform(Physics_Update);

    // 摆放：全屏=cover 铺满；否则=contain 完整居中
    float bw = g_skeletonData->getWidth();
    float bh = g_skeletonData->getHeight();
    float ox = g_skeletonData->getX();
    float oy = g_skeletonData->getY();
    float scale = 1.0f;
    if (bw > 0 && bh > 0) {
        float sw = (float)W / bw;
        float sh = (float)H / bh;
        scale = g_spineFullscreen ? ((sw > sh) ? sw : sh) : ((sw < sh) ? sw : sh);
    }
    scale *= g_spineScaleMul;
    g_skeleton->setScaleX(scale);
    g_skeleton->setScaleY(scale);
    g_skeleton->setX((float)W * 0.5f - (ox + bw * 0.5f) * scale + g_spineOffsetX * (float)W);
    g_skeleton->setY((float)H * 0.5f - (oy + bh * 0.5f) * scale + g_spineOffsetY * (float)H);
    g_skeleton->updateWorldTransform(Physics_Update);

    // 绘制当前帧
    drawSpineCommands(W, H, 1.0f);
}

// 标题页天空盒钩子
// =====================================================================
typedef void (*RenderCubemapFn)(void* self, void* screenContext);
static RenderCubemapFn g_origRenderCubemap = nullptr;
static double g_lastTime = 0.0;

static double nowSeconds() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1000000000.0;
}

// 天空盒钩子：先按原样画天空盒，再把 Spine 覆盖在其上（按钮稍后由游戏画在更上层）
static void hook_renderCubemap(void* self, void* screenContext) {
    // 1. 原样画天空盒（不动任何 GL 状态，避免影响后续按钮/jsonui 渲染）
    bool skipSkybox = g_replaceSkybox && g_spineEnabled && g_skeleton;
    if (!skipSkybox && g_origRenderCubemap) {
        g_origRenderCubemap(self, screenContext);
    }

    // 2. 若已加载 Spine，覆盖在其上（在按钮之下，因为按钮稍后画）
    if (g_spineEnabled && g_skeleton) {
        int vp[4];
        glGetIntegerv(GL_VIEWPORT, vp);
        int W = vp[2], H = vp[3];
        if (W <= 0 || H <= 0) { W = 1080; H = 1920; }

        // 保存 GL 状态
        GLint saveProgram = 0; glGetIntegerv(GL_CURRENT_PROGRAM, &saveProgram);
        GLint saveActiveTex = 0; glGetIntegerv(GL_ACTIVE_TEXTURE, &saveActiveTex);
        GLint saveTex2D = 0; glGetIntegerv(GL_TEXTURE_BINDING_2D, &saveTex2D);
        GLint saveAB = 0; glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &saveAB);
        GLint saveEB = 0; glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &saveEB);
        GLboolean blendOn = glIsEnabled(GL_BLEND);
        GLint sRGB = 0, dRGB = 0, sA = 0, dA = 0;
        glGetIntegerv(GL_BLEND_SRC_RGB, &sRGB);
        glGetIntegerv(GL_BLEND_DST_RGB, &dRGB);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &sA);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &dA);
        GLboolean depthOn = glIsEnabled(GL_DEPTH_TEST);
        GLboolean cullOn  = glIsEnabled(GL_CULL_FACE);
        GLboolean scissorOn = glIsEnabled(GL_SCISSOR_TEST);
        GLboolean depthMaskOn = GL_FALSE;
        glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMaskOn);
        GLint attribEnabled[8];
        for (int i = 0; i < 8; i++) glGetVertexAttribiv((GLuint)i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &attribEnabled[i]);

        glEnable(GL_DEPTH_TEST);   // 尊重深度：Spine 停在按钮之后、天空盒之前
        glDisable(GL_CULL_FACE);
        glEnable(GL_BLEND);
        glDepthMask(GL_FALSE);   // 不写深度缓冲，避免污染

        if (skipSkybox) {
            // 替换模式：清成深色背景
            glDisable(GL_SCISSOR_TEST);
            float savedClear[4];
            glGetFloatv(GL_COLOR_CLEAR_VALUE, savedClear);
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            glClearColor(savedClear[0], savedClear[1], savedClear[2], savedClear[3]);
            if (scissorOn) glEnable(GL_SCISSOR_TEST);
        }

        double now = nowSeconds();
        float delta = (g_lastTime > 0.0) ? (float)(now - g_lastTime) : (1.0f / 60.0f);
        if (delta <= 0.0f || delta > 0.25f) delta = 1.0f / 60.0f;
        g_lastTime = now;

        SpineRender(W, H, delta);

        // 恢复 GL 状态
        glBindBuffer(GL_ARRAY_BUFFER, (GLuint)saveAB);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, (GLuint)saveEB);
        glBindTexture(GL_TEXTURE_2D, (GLuint)saveTex2D);
        glActiveTexture((GLenum)saveActiveTex);
        glUseProgram((GLuint)saveProgram);
        if (blendOn) glEnable(GL_BLEND); else glDisable(GL_BLEND);
        glBlendFuncSeparate((GLenum)sRGB, (GLenum)dRGB, (GLenum)sA, (GLenum)dA);
        glDepthMask(depthMaskOn);
        for (int i = 0; i < 8; i++) {
            if (attribEnabled[i]) glEnableVertexAttribArray((GLuint)i);
            else glDisableVertexAttribArray((GLuint)i);
        }
        if (depthOn) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
        if (cullOn) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
    }
}

void SpineHookTitleScreen() {
    void* sym = Main::findSymbol("_ZN23CubemapBackgroundScreen13renderCubemapER13ScreenContext");
    if (!sym) {
        AddLog("[Spine] 找不到 CubemapBackgroundScreen::renderCubemap 符号，天空盒替换不可用");
        return;
    }
    if (!shadowhook_hook_func_addr(sym, (void*)hook_renderCubemap, (void**)&g_origRenderCubemap)) {
        AddLog("[Spine] 钩挂 renderCubemap 失败");
        return;
    }
    AddLog("[Spine] 已钩挂 CubemapBackgroundScreen::renderCubemap");
}
