#include "ModMenu.h"
#include "main.h"
#include <sys/mman.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <math.h>
#include <cerrno>
#include <imgui.h>

void AddLog(const char* format, ...);

// ============ 强制疾跑（钩 Mob::setSprinting，游戏想关疾跑时强制保持）============
static bool g_forceSprint = false;
typedef void (*SetSprintingFn)(void* self, bool sprinting);
static SetSprintingFn o_setSprinting = nullptr;

static void hook_setSprinting(void* self, bool sprinting) {
    if (g_forceSprint && !sprinting) {
        // 只有水平移动时才强制疾跑（避免站着不动也疾跑）
        float* vel = (float*)((char*)self + 0x2c);  // Entity::getVelocity 返回 this+0x2c
        float h = vel[0] * vel[0] + vel[2] * vel[2];
        if (h > 0.0001f) sprinting = true;
    }
    if (o_setSprinting) o_setSprinting(self, sprinting);
}

// ============ 受伤无抖动（钩 LevelRenderer::bobHurt 置空）============
static bool g_noBobHurt = false;
typedef void (*BobHurtFn)(void* self, void* matrix);
static BobHurtFn o_bobHurt = nullptr;

static void hook_bobHurt(void* self, void* matrix) {
    if (g_noBobHurt) return;  // 无抖动：跳过
    if (o_bobHurt) o_bobHurt(self, matrix);
}

void ModHookBobHurt() {
    void* sym = Main::findSymbol("_ZN13LevelRenderer7bobHurtER6Matrixf");
    if (!sym) { AddLog("[Mod] 找不到 LevelRenderer::bobHurt"); return; }
    if (!shadowhook_hook_func_addr(sym, (void*)hook_bobHurt, (void**)&o_bobHurt)) {
        AddLog("[Mod] 钩挂 bobHurt 失败");
        return;
    }
    AddLog("[Mod] 已钩挂 LevelRenderer::bobHurt（受伤无抖动）");
}

void ModHookSprint() {
    void* sym = Main::findSymbol("_ZN3Mob12setSprintingEb");
    if (!sym) { AddLog("[Mod] 找不到 Mob::setSprinting"); return; }
    if (!shadowhook_hook_func_addr(sym, (void*)hook_setSprinting, (void**)&o_setSprinting)) {
        AddLog("[Mod] 钩挂 Mob::setSprinting 失败");
        return;
    }
    AddLog("[Mod] 已钩挂 Mob::setSprinting（强制疾跑）");
}

struct ModFeature {
    const char* name;
    uint32_t offset;
    float defVal;     // 原值（取消勾选恢复用）
    float modVal;     // 勾选后写入的值（滑块时不用）
    bool  slider;     // true=滑块
    float minV, maxV; // 滑块范围
    float curVal;     // 当前实际写入内存的值
};

static ModFeature g_mods[] = {
    // ===== 开关类（勾选写入 modVal，取消恢复 defVal）=====
    { "隐藏按钮",          0x2f4eb4, 0.0f,      1.0f,   false, 0, 0, 0.0f },
    { "自动左前方行走",    0x386d9c, 0.0f,      1.0f,   false, 0, 0, 0.0f },
    { "屏蔽雨",            0x448afc, 0.1f,      (float)nan(""), false, 0, 0, 0.1f },
    { "屏蔽水",            0x4956b0, 0.0f,      (float)nan(""), false, 0, 0, 0.0f },
    { "怪物原地扣血",      0x49dfc0, 0.85f,     (float)nan(""), false, 0, 0, 0.85f },
    { "无饥饿",            0x57d800, 100.0f,    0.0f,   false, 0, 0, 100.0f },
    { "显示调试信息",      0x6b73ec, 0.0f,      1.0f,   false, 0, 0, 0.0f },
    { "水面结冰",          0x6b918c, 0.15f,     1000.0f,false, 0, 0, 0.15f },
    { "第三人称穿墙",      0x46890c, 0.1f,      10000.0f,false,0, 0, 0.1f },
    { "高亮白色阴影",      0x46d878, 0.1f,      1.0f,   false, 0, 0, 0.1f },

    // ===== 滑块类 =====
    { "血条倾斜度",        0x3113e8, 0.1f,   0.0f, true, 0.0f, 2.0f, 0.1f },
    { "Hud字体位置",       0x3187c4, 0.01f,  0.0f, true, 0.0f, 0.1f, 0.01f },
    { "灵敏度",            0x360594, 0.4f,   0.0f, true, 0.0f, 2.0f, 0.4f },
    { "粒子大小",          0x361370, 0.1f,   0.0f, true, 0.0f, 5.0f, 0.1f },
    { "潜行移速",          0x386d98, 0.3f,   0.0f, true, 0.0f, 2.0f, 0.3f },
    { "死亡爆炸特效",      0x3914f0, 0.9f,   0.0f, true, 0.0f, 10.0f, 0.9f },
    { "挖掘爆炸特效",      0x39386c, 0.2f,   0.0f, true, 0.0f, 20.0f, 0.2f },
    { "飞行二段跳",        0x42c1f0, 0.15f,  0.0f, true, 0.0f, 2.0f, 0.15f },
    { "DJ闪屏",            0x44950c, 0.1f,   0.0f, true, 0.0f, 5.0f, 0.1f },
    { "光照效果",          0x44fcf0, 255.0f, 0.0f, true, 0.0f, 1000.0f, 255.0f },
    { "渲染透视",          0x46d5d0, 0.1f,   0.0f, true, 0.0f, 1000.0f, 0.1f },
    { "可视距离",          0x46d5d4, 0.05f,  0.0f, true, 0.0f, 2.0f, 0.05f },
    { "阴影大小",          0x49dd9c, 0.8f,   0.0f, true, 0.0f, 2.0f, 0.8f },
    { "岩浆垂直判定",      0x4a04d4, 0.4f,   0.0f, true, 0.0f, 2.0f, 0.4f },
    { "大陆地着水",        0x4a0abc, 0.4f,   0.0f, true, 0.0f, 2.0f, 0.4f },
    { "全局速度",          0x4be9f0, 0.001f, 0.0f, true, 0.0f, 0.05f, 0.001f },
    { "疾跑跳远",          0x4cfd34, 0.2f,   0.0f, true, 0.0f, 5.0f, 0.2f },
    { "手的位置",          0x4cfdec, 0.0f,   0.0f, true, -2.0f, 2.0f, 0.0f },
    { "飞行速度",          0x51356c, 0.6f,   0.0f, true, 0.0f, 2.0f, 0.6f },
    { "弓箭蓄力",          0x517a30, 0.05f,  0.0f, true, 0.0f, 1.0f, 0.05f },
    { "空中挖掘速度",      0x554c90, 0.2f,   0.0f, true, 0.0f, 2.0f, 0.2f },
    { "精神病模式",        0x6b8be4, 3.14159f, 0.0f, true, 0.0f, 30.0f, 3.14159f },
    { "视角高度",          0x6b8ea0, 1.62f,  0.0f, true, 0.0f, 5.0f, 1.62f },
    { "蓝色云朵",          0x616974, 0.15f,  0.0f, true, 0.0f, 1.0f, 0.15f },
};
static const int g_modCount = (int)(sizeof(g_mods) / sizeof(g_mods[0]));
static const char* kModConfigPath = "/storage/emulated/0/games/com.mojang/mod_config.txt";

// modWrite 前向声明（定义在后面）
static bool modWrite(uint32_t offset, const void* data, size_t len);

// ===================== 字节补丁（改机器码）=====================
struct BytePatch {
    const char* name;
    const char* symbol;   // 函数符号（可选，运行时解析地址）
    uint32_t offset;      // 固定偏移（symbol 为空时用）
    const char* origHex;  // 原值字节
    const char* modHex;   // 修改字节
    int len;              // 字节数
    bool enabled;
    uint32_t resolved;    // 解析后的实际偏移
    bool resolvable;
};

static BytePatch g_bytes[] = {
    { "解锁所有皮肤",     nullptr,                                    0x3956b8, "10b50446", "00207047", 4, false, 0, true },
    { "点击页面HUD不隐藏",nullptr,                                    0x2cb44c, "00",       "01",       1, false, 0, true },
    { "优化内存",         nullptr,                                    0x3ffca0, "3020",     "2820",     2, false, 0, true },
    { "药水图标闪烁",     nullptr,                                    0x2f51c2, "b8dc",     "b8db",     2, false, 0, true },
    { "隐身效果失效",     nullptr,                                    0x4d256a, "51d0",     "51d1",     2, false, 0, true },
    { "地形透视",         nullptr,                                    0x447502, "82f0",     "00bf",     2, false, 0, true },
    { "修复聊天框Bug",    "_ZNK10ChatScreen17closeOnPlayerHurtEv",    0,        "0120",     "0220",     2, false, 0, false },
    { "使用物品动画",     nullptr,                                    0x4FE5C0, "d0f8c80d", "002000bf", 4, false, 0, true },
    { "切换Win10UI",     nullptr,                                    0x2caa4c, "01",       "00",       1, false, 0, true },
    { "手持物品放大",     nullptr,                                    0x486044, "4ff07f53", "4ff00113", 4, false, 0, true },
};
static const int g_byteCount = (int)(sizeof(g_bytes) / sizeof(g_bytes[0]));

static int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool hexToBytes(const char* hex, unsigned char* out, int len) {
    for (int i = 0; i < len; i++) {
        int hi = hexVal(hex[i * 2]);
        int lo = hexVal(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (unsigned char)((hi << 4) | lo);
    }
    return true;
}

static void byteResolveAll() {
    for (int i = 0; i < g_byteCount; i++) {
        BytePatch& b = g_bytes[i];
        if (b.symbol) {
            void* sym = Main::findSymbol(b.symbol);
            if (sym && Main::baseAddress) {
                b.resolved = (uint32_t)((uintptr_t)sym - Main::baseAddress);
                b.resolvable = true;
            } else {
                b.resolvable = false;
                AddLog("[Mod] 找不到符号 %s", b.symbol);
            }
        } else {
            b.resolved = b.offset;
            b.resolvable = true;
        }
    }
}

static void byteApplyAll() {
    for (int i = 0; i < g_byteCount; i++) {
        BytePatch& b = g_bytes[i];
        if (!b.resolvable || !b.enabled) continue;
        unsigned char bytes[8];
        if (hexToBytes(b.modHex, bytes, b.len)) modWrite(b.resolved, bytes, b.len);
    }
}

static bool modWrite(uint32_t offset, const void* data, size_t len) {
    if (Main::baseAddress == 0) return false;
    uintptr_t addr = Main::baseAddress + offset;
    long page = sysconf(_SC_PAGESIZE);
    if (page <= 0) page = 4096;
    uintptr_t start = addr & ~(uintptr_t)(page - 1);
    size_t span = (size_t)((addr + len - start + (uintptr_t)page - 1) & ~(uintptr_t)(page - 1));
    if (mprotect((void*)start, span, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        AddLog("[Mod] mprotect 失败 offset=0x%x: %s", offset, strerror(errno));
        return false;
    }
    memcpy((void*)addr, data, len);
    mprotect((void*)start, span, PROT_READ | PROT_EXEC);
    __builtin___clear_cache((char*)addr, (char*)(addr + len));
    return true;
}

static void modWriteFloat(int i) {
    modWrite(g_mods[i].offset, &g_mods[i].curVal, sizeof(float));
}

static void modApplyAll() {
    for (int i = 0; i < g_modCount; i++) modWriteFloat(i);
}

void ModLoadConfig() {
    byteResolveAll();
    FILE* f = fopen(kModConfigPath, "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            int idx = 0;
            float val = 0.0f;
            if (sscanf(line, "mod_%d=%f", &idx, &val) == 2 && idx >= 0 && idx < g_modCount) {
                g_mods[idx].curVal = val;
            }
            int bi = 0, bv = 0;
            if (sscanf(line, "bp_%d=%d", &bi, &bv) == 2 && bi >= 0 && bi < g_byteCount) {
                g_bytes[bi].enabled = (bv != 0);
            }
            int si = 0;
            if (sscanf(line, "sprint=%d", &si) == 1) g_forceSprint = (si != 0);
            int hi = 0;
            if (sscanf(line, "bobhurt=%d", &hi) == 1) g_noBobHurt = (hi != 0);
        }
        fclose(f);
        AddLog("[Mod] 配置已加载 (%d 项)", g_modCount);
    }
    // 字节补丁启动时应用（Win10UI 等需在游戏初始化前生效）；浮点补丁仍手动「重新应用全部」
    byteApplyAll();
}

void ModSaveConfig() {
    FILE* f = fopen(kModConfigPath, "w");
    if (!f) return;
    for (int i = 0; i < g_modCount; i++) {
        fprintf(f, "mod_%d=%f\n", i, g_mods[i].curVal);
    }
    for (int i = 0; i < g_byteCount; i++) {
        fprintf(f, "bp_%d=%d\n", i, g_bytes[i].enabled ? 1 : 0);
    }
    fprintf(f, "sprint=%d\n", g_forceSprint ? 1 : 0);
    fprintf(f, "bobhurt=%d\n", g_noBobHurt ? 1 : 0);
    fclose(f);
    AddLog("[Mod] 配置已保存");
}

void ModDrawUI() {
    bool changed = false;
    for (int i = 0; i < g_modCount; i++) {
        ModFeature& m = g_mods[i];
        if (m.slider) {
            if (ImGui::SliderFloat(m.name, &m.curVal, m.minV, m.maxV)) {
                changed = true;
                modWriteFloat(i);
            }
        } else {
            bool on = (m.curVal != m.defVal);
            if (ImGui::Checkbox(m.name, &on)) {
                m.curVal = on ? m.modVal : m.defVal;
                changed = true;
                modWriteFloat(i);
            }
        }
    }

    if (ImGui::Checkbox("强制疾跑", &g_forceSprint)) changed = true;
    if (ImGui::Checkbox("受伤无抖动", &g_noBobHurt)) changed = true;

    ImGui::Separator();
    ImGui::TextDisabled("字节补丁（改机器码，谨慎）");
    for (int i = 0; i < g_byteCount; i++) {
        BytePatch& b = g_bytes[i];
        if (ImGui::Checkbox(b.name, &b.enabled)) {
            changed = true;
            unsigned char bytes[8];
            const char* hex = b.enabled ? b.modHex : b.origHex;
            if (hexToBytes(hex, bytes, b.len)) modWrite(b.resolved, bytes, b.len);
        }
    }

    ImGui::Separator();
    if (ImGui::Button("重新应用全部")) {
        modApplyAll();
        byteApplyAll();
        AddLog("[Mod] 已重新应用全部");
    }

    if (changed) ModSaveConfig();
}
