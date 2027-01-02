#include "ShaderHook.h"
#include "main.h"
#include "SpineMain.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <fstream>
#include <streambuf>
#include <sys/stat.h>

static bool g_shaderEnabled = false;
static const char* SHADER_DIR = "/storage/emulated/0/MCPESHADER";

bool& ShaderGetEnabled() { return g_shaderEnabled; }

void ShaderLoadConfig() {
    FILE* f = fopen("/storage/emulated/0/games/com.mojang/shader_config.txt", "r");
    if (!f) return;
    char line[64];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "shader=", 7) == 0) {
            g_shaderEnabled = (atoi(line + 7) != 0);
        }
    }
    fclose(f);
}

void ShaderSaveConfig() {
    FILE* f = fopen("/storage/emulated/0/games/com.mojang/shader_config.txt", "w");
    if (!f) return;
    fprintf(f, "shader=%d\n", g_shaderEnabled ? 1 : 0);
    fclose(f);
}

// ---- readAssetFile hook ----
// 符号: _ZN21AppPlatform_android2313readAssetFileERKSs
// 签名: void readAssetFile(std::string* ret, AppPlatform_android23* this, const std::string& path)
// R0=ret, R1=this, R2=&path  (softfp, NRVO)
typedef void (*readAssetFile_t)(void* ret, void* self, const std::string* path);
static readAssetFile_t g_origReadAssetFile = nullptr;

// 读外部文件到 std::string
static bool readFileToString(const char* path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) return false;
    out.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return true;
}

// hook 函数
static void hook_readAssetFile(void* ret, void* self, const std::string* path) {
    if (g_shaderEnabled && path) {
        // 获取路径字符串
        const char* p = path->c_str();
        if (p && (strncmp(p, "shaders/", 8) == 0 || strncmp(p, "materials/", 10) == 0)) {
            // 尝试从光影目录读
            char fullPath[256];
            snprintf(fullPath, sizeof(fullPath), "%s/%s", SHADER_DIR, p);
            std::string content;
            if (readFileToString(fullPath, content)) {
                // 直接填充返回值
                // std::string 在 gnustl 里可以直接赋值
                *(std::string*)ret = content;
                return;
            }
            // 光影目录没有这个文件（可能是 0.14.1 缺的），走原版
        }
    }
    // 走原版
    if (g_origReadAssetFile) {
        g_origReadAssetFile(ret, self, path);
    }
}

void ShaderHook() {
    // 先 hook android23 版本（API >= 23）
    void* sym = Main::findSymbol("_ZN21AppPlatform_android2313readAssetFileERKSs");
    if (sym) {
        if (shadowhook_hook_func_addr(sym, (void*)hook_readAssetFile, (void**)&g_origReadAssetFile)) {
            AddLog("[Shader] 已钩挂 AppPlatform_android23::readAssetFile");
        } else {
            AddLog("[Shader] 钩挂 android23 readAssetFile 失败");
        }
    } else {
        // fallback: hook 旧版 android
        sym = Main::findSymbol("_ZN19AppPlatform_android13readAssetFileERKSs");
        if (sym) {
            shadowhook_hook_func_addr(sym, (void*)hook_readAssetFile, (void**)&g_origReadAssetFile);
            AddLog("[Shader] 已钩挂 AppPlatform_android::readAssetFile (旧版)");
        } else {
            AddLog("[Shader] 找不到 readAssetFile 符号");
        }
    }
}
