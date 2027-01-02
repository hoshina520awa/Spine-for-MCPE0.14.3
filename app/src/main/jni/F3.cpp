#include "F3.h"
#include "main.h"
#include "mcpe/MinecraftGame.h"
#include "mcpe/Minecraft.h"
#include "mcpe/Level.h"
#include "mcpe/Entity.h"
#include "mcpe/Player.h"
#include "mcpe/LocalPlayer.h"
#include "mcpe/HitResult.h"
#include "mcpe/Vec.h"
#include <cstdio>
#include <cstring>
#include <cmath>
#include "imgui.h"


extern int imgui_Width;
extern int imgui_Height;

static bool g_f3Visible = false;

bool& F3GetVisible() { return g_f3Visible; }

void F3Draw() {
    if (!g_f3Visible) return;

    MinecraftClient* mc = MinecraftClient::getInstance();
    if (!mc) return;

    float sx = (float)imgui_Width, sy = (float)imgui_Height;
    if (sx <= 0 || sy <= 0) return;

    // 收集数据
    const char* screenName = "";
    std::string sn = mc->getScreenName();
    screenName = sn.c_str();

    LocalPlayer* local = mc->getLocalPlayer();
    Vec3 pos(0, 0, 0), vel(0, 0, 0);
    float yaw = 0, pitch = 0;
    int typeId = 0;
    if (local) {
        pos = local->getPos();
        vel = local->getVelocity();
        yaw = local->yaw;
        pitch = local->pitch;
        typeId = local->getTypeId();
    }

    Minecraft* server = mc->getServer();
    Level* level = server ? server->getLevel() : nullptr;
    int gameTime = level ? level->getTime() : 0;
    unsigned int seed = level ? level->getSeed() : 0;
    bool dayCycle = level ? level->isDayCycleActive() : false;

    HitResult const* hr = level ? &level->getHitResult() : nullptr;

    float fps = ImGui::GetIO().Framerate;
    int dimW = mc->getWidth(), dimH = mc->getHeight();

    // 朝向
    const char* facing;
    float y = yaw;
    while (y < 0) y += 360;
    while (y >= 360) y -= 360;
    if (y >= 45 && y < 135) facing = "西 (-X)";
    else if (y >= 135 && y < 225) facing = "北 (-Z)";
    else if (y >= 225 && y < 315) facing = "东 (+X)";
    else facing = "南 (+Z)";

    // 时间格式化
    int ticks = gameTime;
    int hours = (ticks / 1000 + 6) % 24;
    int mins = (ticks % 1000) * 60 / 1000;
    char timeStr[32];
    snprintf(timeStr, sizeof(timeStr), "%02d:%02d", hours, mins);

    // 构建文本
    char buf[1024];
    snprintf(buf, sizeof(buf),
        "Minecraft 0.14.3 (MCPE)\n"
        "FPS: %.1f / 渲染尺寸: %dx%d\n"
        "屏幕: %s\n"
        "------------------\n"
        "玩家 XYZ: %.2f / %.2f / %.2f\n"
        "区块: %d, %d\n"
        "速度: %.3f / %.3f / %.3f\n"
        "朝向: %s (yaw %.1f, pitch %.1f)\n"
        "实体类型 ID: %d\n"
        "------------------\n"
        "世界时间: %s (%d ticks)\n"
        "种子: %u\n"
        "日夜循环: %s\n"
        "------------------\n"
        "准心目标: %s",
        fps, dimW, dimH,
        screenName,
        pos.x, pos.y, pos.z,
        (int)(pos.x / 16), (int)(pos.z / 16),
        vel.x, vel.y, vel.z,
        facing, yaw, pitch,
        typeId,
        timeStr, gameTime,
        seed,
        dayCycle ? "是" : "否",
        (hr && hr->entity) ? "实体" : (hr && hr->type == 0 ? "方块" : "无"));

    // 画半透明背景 + 文本
    ImVec2 ts = ImGui::CalcTextSize(buf);
    float pw = ts.x + 20.0f, ph = ts.y + 16.0f;
    float px = 6.0f, py = 6.0f;
    // 如果左上角有 FPS 窗，往下放
    py = 50.0f;

    ImGui::SetNextWindowPos(ImVec2(px, py), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(pw, ph), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.92f, 0.94f, 0.97f, 0.82f));
    ImGui::Begin("##f3", nullptr,
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.05f, 0.05f, 0.08f, 1.0f));
    ImGui::TextUnformatted(buf);
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}
