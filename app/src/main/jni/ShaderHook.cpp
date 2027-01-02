#include "ShaderHook.h"
#include "main.h"
#include "SpineMain.h"
#include <cstdio>
#include <cstring>
#include <string>

static bool g_shaderEnabled = false;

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
// gnustl 的 std::string 是 COW，4 字节（一个指针），按值返回在 r0
// 签名: std::string readAssetFile(this, const std::string& path)
//       r0=this, r1=&path, 返回 std::string(4字节) 在 r0
typedef std::string (*readAssetFile_t)(void* self, const std::string* path);
static readAssetFile_t g_origReadAssetFile = nullptr;

static std::string hook_readAssetFile(void* self, const std::string* path) {
    if (g_shaderEnabled && path) {
        const char* p = path->c_str();
        if (p && (strncmp(p, "shaders/", 8) == 0 || strncmp(p, "materials/", 10) == 0)) {
            // 重定向到内置光影目录 assets/shaderpack/
            std::string newPath = "shaderpack/";
            newPath += *path;
            std::string result = g_origReadAssetFile(self, &newPath);
            if (!result.empty()) return result;
            // 光影目录没有这个文件，回退原版
        }
    }
    return g_origReadAssetFile(self, path);
}

void ShaderHook() {
    void* sym = Main::findSymbol("_ZN21AppPlatform_android2313readAssetFileERKSs");
    if (!sym) {
        sym = Main::findSymbol("_ZN19AppPlatform_android13readAssetFileERKSs");
    }
    if (!sym) {
        AddLog("[Shader] 找不到 readAssetFile 符号");
        return;
    }
    if (shadowhook_hook_func_addr(sym, (void*)hook_readAssetFile, (void**)&g_origReadAssetFile)) {
        AddLog("[Shader] 已钩挂 readAssetFile，光影开关=%d", g_shaderEnabled ? 1 : 0);
    } else {
        AddLog("[Shader] 钩挂 readAssetFile 失败");
    }
}
