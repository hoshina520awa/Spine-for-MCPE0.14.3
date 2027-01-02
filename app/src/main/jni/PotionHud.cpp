#include "PotionHud.h"
#include "main.h"
#include "mcpe/MinecraftGame.h"
#include "mcpe/LocalPlayer.h"
#include "mcpe/Mob.h"
#include "mcpe/MobEffect.h"
#include <cstdio>
#include <vector>
#include "imgui.h"

extern int imgui_Width;
extern int imgui_Height;

static bool g_potionVisible = true;
bool& PotionHudGetVisible() { return g_potionVisible; }

struct EffectInfo {
    int id;
    const char* name;
    float r, g, b;
};

static EffectInfo getEffectInfo(int id) {
    switch (id) {
        case 1:  return {1, "速度", 0.3f, 0.8f, 1.0f};
        case 2:  return {2, "缓慢", 0.5f, 0.6f, 0.7f};
        case 3:  return {3, "急迫", 0.9f, 0.8f, 0.2f};
        case 4:  return {4, "挖掘疲劳", 0.5f, 0.5f, 0.4f};
        case 5:  return {5, "力量", 1.0f, 0.3f, 0.2f};
        case 6:  return {6, "瞬间治疗", 1.0f, 0.4f, 0.6f};
        case 7:  return {7, "瞬间伤害", 0.6f, 0.1f, 0.1f};
        case 8:  return {8, "跳跃提升", 0.4f, 0.9f, 0.4f};
        case 9:  return {9, "反胃", 0.6f, 0.3f, 0.7f};
        case 10: return {10, "再生", 1.0f, 0.5f, 0.7f};
        case 11: return {11, "抗性提升", 0.6f, 0.4f, 0.2f};
        case 12: return {12, "抗火", 1.0f, 0.6f, 0.1f};
        case 13: return {13, "水下呼吸", 0.3f, 0.6f, 0.9f};
        case 14: return {14, "隐身", 0.8f, 0.8f, 0.9f};
        case 15: return {15, "失明", 0.1f, 0.1f, 0.1f};
        case 16: return {16, "夜视", 0.2f, 0.3f, 0.6f};
        case 17: return {17, "饥饿", 0.6f, 0.4f, 0.2f};
        case 18: return {18, "虚弱", 0.5f, 0.5f, 0.5f};
        case 19: return {19, "中毒", 0.3f, 0.7f, 0.2f};
        case 20: return {20, "凋零", 0.2f, 0.2f, 0.2f};
        case 21: return {21, "生命提升", 1.0f, 0.4f, 0.3f};
        case 22: return {22, "伤害吸收", 0.9f, 0.8f, 0.2f};
        case 23: return {23, "饱和", 0.8f, 0.6f, 0.4f};
        default: return {id, "效果", 0.7f, 0.7f, 0.7f};
    }
}

static const char* roman(int level) {
    switch (level) {
        case 1: return "";
        case 2: return "II";
        case 3: return "III";
        case 4: return "IV";
        case 5: return "V";
        case 6: return "VI";
        case 7: return "VII";
        default: return "";
    }
}

void PotionHudDraw() {
    if (!g_potionVisible) return;
    MinecraftClient* mc = MinecraftClient::getInstance();
    if (!mc) return;
    LocalPlayer* local = mc->getLocalPlayer();
    if (!local) return;

    float sx = (float)imgui_Width, sy = (float)imgui_Height;
    if (sx <= 0 || sy <= 0) return;

    // 读取活跃效果
    std::vector<MobEffectInstance>& effects = local->getAllEffects();
    int count = (int)effects.size();
    if (count <= 0) return;

    // 左边缘中央，垂直堆叠
    float x = 4.0f;
    float slotH = 26.0f;
    float totalH = (float)count * slotH;
    float y0 = (sy - totalH) * 0.5f;

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    for (int i = 0; i < count; i++) {
        MobEffectInstance& e = effects[i];
        EffectInfo info = getEffectInfo(e.potionId);
        int lvl = e.amplifier + 1;

        char txt[64];
        if (e.duration < 0 || e.duration > 1000000) {
            snprintf(txt, sizeof(txt), "%s%s", info.name, roman(lvl));
        } else {
            int sec = e.duration / 20;
            snprintf(txt, sizeof(txt), "%s%s  %d:%02d", info.name, roman(lvl), sec / 60, sec % 60);
        }

        float ty = y0 + (float)i * slotH;
        // 半透明背景条
        dl->AddRectFilled(ImVec2(x - 1.0f, ty - 1.0f), ImVec2(x + 118.0f, ty + 23.0f),
            ImGui::GetColorU32(ImVec4(0.0f, 0.0f, 0.0f, 0.55f)), 4.0f);
        // 图标色块
        ImU32 c = ImGui::GetColorU32(ImVec4(info.r, info.g, info.b, 1.0f));
        dl->AddRectFilled(ImVec2(x + 2.0f, ty + 5.0f), ImVec2(x + 15.0f, ty + 18.0f), c, 3.0f);
        dl->AddRect(ImVec2(x + 2.0f, ty + 5.0f), ImVec2(x + 15.0f, ty + 18.0f),
            ImGui::GetColorU32(ImVec4(0.0f, 0.0f, 0.0f, 0.6f)), 3.0f, 0, 1.0f);
        // 文字
        dl->AddText(ImVec2(x + 19.0f, ty + 4.0f), ImGui::GetColorU32(ImVec4(1.0f, 1.0f, 1.0f, 1.0f)), txt);
    }
}
