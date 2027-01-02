#include "PotionHud.h"
#include "main.h"
#include "mcpe/MinecraftGame.h"
#include "mcpe/LocalPlayer.h"
#include "mcpe/Mob.h"
#include "mcpe/MobEffect.h"
#include <cstdio>
#include <vector>
#include <string>
#include "imgui.h"

extern int imgui_Width;
extern int imgui_Height;

static bool g_potionVisible = true;
bool& PotionHudGetVisible() { return g_potionVisible; }

static const char* effectName(int id) {
    switch (id) {
        case 1: return "Speed";
        case 2: return "Slowness";
        case 3: return "Haste";
        case 4: return "Mining Fatigue";
        case 5: return "Strength";
        case 6: return "Instant Health";
        case 7: return "Instant Damage";
        case 8: return "Jump Boost";
        case 9: return "Nausea";
        case 10: return "Regeneration";
        case 11: return "Resistance";
        case 12: return "Fire Resistance";
        case 13: return "Water Breathing";
        case 14: return "Invisibility";
        case 15: return "Blindness";
        case 16: return "Night Vision";
        case 17: return "Hunger";
        case 18: return "Weakness";
        case 19: return "Poison";
        case 20: return "Wither";
        case 21: return "Health Boost";
        case 22: return "Absorption";
        case 23: return "Saturation";
        default: return "Unknown";
    }
}

static const char* roman(int level) {
    static const char* r[] = {"", "II", "III", "IV", "V", "VI", "VII"};
    if (level >= 2 && level <= 7) return r[level - 1];
    return "";
}

// 获取游戏内部的 MobEffect* 数组（mMobEffects, 24个指针）
static MobEffect** getMobEffectsArr() {
    static MobEffect** arr = nullptr;
    if (!arr) {
        arr = (MobEffect**)Main::findSymbol("_ZN9MobEffect11mMobEffectsE");
    }
    return arr;
}

static ImVec4 colorFromInt(int c) {
    float a = ((c >> 24) & 0xFF) / 255.0f;
    float r = ((c >> 16) & 0xFF) / 255.0f;
    float g = ((c >> 8) & 0xFF) / 255.0f;
    float b = (c & 0xFF) / 255.0f;
    if (a <= 0.0f) a = 1.0f;
    return ImVec4(r, g, b, a);
}

void PotionHudDraw() {
    if (!g_potionVisible) return;
    MinecraftClient* mc = MinecraftClient::getInstance();
    if (!mc) return;
    LocalPlayer* local = mc->getLocalPlayer();
    if (!local) return;

    float sx = (float)imgui_Width, sy = (float)imgui_Height;
    if (sx <= 0 || sy <= 0) return;

    std::vector<MobEffectInstance>& effects = local->getAllEffects();

    // 过滤出真实有效效果（potionId>0 && duration>0）
    struct DispEffect {
        int id;
        int duration;
        int amplifier;
        int color;
    };
    DispEffect disp[32];
    int n = 0;

    for (size_t i = 0; i < effects.size() && n < 32; i++) {
        MobEffectInstance& e = effects[i];
        int id = e.potionId;
        int dur = e.duration;
        if (id <= 0 || dur <= 0) continue;
        int color = 0;
        MobEffect** arr = getMobEffectsArr();
        if (arr && id >= 0 && id < 24 && arr[id]) {
            color = arr[id]->getColor();
        }
        disp[n].id = id;
        disp[n].duration = dur;
        disp[n].amplifier = e.amplifier;
        disp[n].color = color;
        n++;
    }
    if (n <= 0) return;

    // 原版 HUD: 左边缘中央, 25x25 图标方块, 向下堆叠
    float iconSize = 28.0f;
    float gap = 8.0f;  // 间隔大一点
    float totalH = (float)n * (iconSize + gap) - gap;
    float y0 = (sy - totalH) * 0.5f;
    float x = 3.0f;

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    for (int i = 0; i < n; i++) {
        float ty = y0 + (float)i * (iconSize + gap);
        ImVec4 col = colorFromInt(disp[i].color);
        if (disp[i].color == 0) col = ImVec4(0.7f, 0.7f, 0.7f, 1.0f);

        // 深色边框背景
        dl->AddRectFilled(ImVec2(x, ty), ImVec2(x + iconSize, ty + iconSize),
            ImGui::GetColorU32(ImVec4(0.0f, 0.0f, 0.0f, 0.45f)), 3.0f);
        // 效果颜色填充
        dl->AddRectFilled(ImVec2(x + 1.0f, ty + 1.0f), ImVec2(x + iconSize - 1.0f, ty + iconSize - 1.0f),
            ImGui::GetColorU32(ImVec4(col.x * 0.7f, col.y * 0.7f, col.z * 0.7f, 0.9f)), 2.0f);

        // 时间
        int sec = disp[i].duration / 20;
        char timeBuf[16];
        if (sec >= 3600) snprintf(timeBuf, sizeof(timeBuf), "%d:%02d", sec / 3600, (sec % 3600) / 60);
        else snprintf(timeBuf, sizeof(timeBuf), "%d:%02d", sec / 60, sec % 60);

        // 效果名+等级
        const char* name = effectName(disp[i].id);
        const char* rm = roman(disp[i].amplifier + 1);
        char nameBuf[64];
        snprintf(nameBuf, sizeof(nameBuf), "%s %s", name, rm);

        dl->AddText(ImVec2(x + iconSize + 4.0f, ty + 1.0f),
            ImGui::GetColorU32(ImVec4(1.0f, 1.0f, 1.0f, 1.0f)), nameBuf);
        dl->AddText(ImVec2(x + iconSize + 4.0f, ty + 14.0f),
            ImGui::GetColorU32(ImVec4(0.7f, 0.7f, 0.7f, 1.0f)), timeBuf);
        // 效果之间加横线（最后一个不加）
        if (i < n - 1) {
            float ly = ty + iconSize + gap * 0.5f;
            dl->AddLine(ImVec2(x, ly), ImVec2(x + iconSize + 80.0f, ly),
                ImGui::GetColorU32(ImVec4(0.5f, 0.5f, 0.5f, 0.4f)), 1.0f);
        }
    }
}
