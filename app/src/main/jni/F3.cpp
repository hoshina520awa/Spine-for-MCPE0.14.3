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

// 从 Esp.cpp 借用投影（声明一下）
extern float g_espFov;
extern float g_eyeHeight;
struct Vec3;
static bool f3WorldToScreen(const Vec3& camPos, const Vec3& view, float fovY, float sx, float sy, const Vec3& wp, float& outX, float& outY);


extern int imgui_Width;
extern int imgui_Height;

static bool g_f3Visible = false;

bool& F3GetVisible() { return g_f3Visible; }

// ---- 投影（和 ESP 同一套）----
struct Vec3;
static Vec3 f3Cross(const Vec3& a, const Vec3& b);
static Vec3 f3Norm(const Vec3& v);
static bool f3W2S(const Vec3& camPos, const Vec3& view, float fovY, float sx, float sy, const Vec3& wp, float& outX, float& outY);

static Vec3 f3Cross(const Vec3& a, const Vec3& b) {
    return Vec3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static Vec3 f3Norm(const Vec3& v) {
    float l = v.length();
    return l > 0.0001f ? Vec3(v.x / l, v.y / l, v.z / l) : Vec3(0, 0, 0);
}
static bool f3W2S(const Vec3& camPos, const Vec3& view, float fovY, float sx, float sy, const Vec3& wp, float& outX, float& outY) {
    Vec3 right = f3Norm(f3Cross(view, Vec3(0, 1, 0)));
    Vec3 up = f3Cross(right, view);
    Vec3 rel = wp - camPos;
    float dx = rel.dot(right);
    float dy = rel.dot(up);
    float dz = rel.dot(view);
    if (dz < 0.1f) return false;
    float focal = (sy * 0.5f) / tanf(fovY * 0.5f);
    outX = sx * 0.5f + dx * focal / dz;
    outY = sy * 0.5f - dy * focal / dz;
    return true;
}

// 画区块边界
static void drawChunkBorders(ImDrawList* dl, const Vec3& camPos, float yaw, float pitch, float fovY, float sx, float sy) {
    float yr = yaw * 3.14159265f / 180.0f;
    float pr = pitch * 3.14159265f / 180.0f;
    Vec3 view(-sinf(yr) * cosf(pr), sinf(pr), cosf(yr) * cosf(pr));
    int cx = (int)(camPos.x) / 16;
    int cz = (int)(camPos.z) / 16;
    ImU32 col = ImGui::GetColorU32(ImVec4(0.2f, 0.4f, 1.0f, 0.5f));
    for (int dz = -3; dz <= 3; dz++) {
        for (int dx = -3; dx <= 3; dx++) {
            int bx = (cx + dx) * 16;
            int bz = (cz + dz) * 16;
            // 画四条竖线（区块边界）
            for (int corner = 0; corner < 4; corner++) {
                float cwx = (float)(bx + (corner == 1 || corner == 2 ? 16 : 0));
                float cwz = (float)(bz + (corner >= 2 ? 16 : 0));
                Vec3 bottom(cwx, camPos.y - 20.0f, cwz);
                Vec3 top(cwx, camPos.y + 20.0f, cwz);
                float bx1, by1, bx2, by2;
                if (!f3W2S(camPos, view, fovY, sx, sy, bottom, bx1, by1)) continue;
                if (!f3W2S(camPos, view, fovY, sx, sy, top, bx2, by2)) continue;
                dl->AddLine(ImVec2(bx1, by1), ImVec2(bx2, by2), col, 1.0f);
            }
        }
    }
}

// 画投掷物轨迹预测（抛物线）
static void drawTrajectory(ImDrawList* dl, const Vec3& camPos, float yaw, float pitch, float fovY, float sx, float sy, const Vec3& launchPos, const Vec3& initVel) {
    float yr = yaw * 3.14159265f / 180.0f;
    float pr = pitch * 3.14159265f / 180.0f;
    Vec3 view(-sinf(yr) * cosf(pr), sinf(pr), cosf(yr) * cosf(pr));
    ImU32 col = ImGui::GetColorU32(ImVec4(1.0f, 0.8f, 0.2f, 0.8f));
    Vec3 cur = launchPos;
    Vec3 vel = initVel;
    float g = 0.08f;  // MCPE 重力
    float drag = 0.99f;
    float px = -1, py = -1;
    bool hasPrev = false;
    for (int step = 0; step < 300; step++) {
        cur = cur + vel * 0.05f;  // 每步 50ms
        vel.y -= g * 0.05f;
        vel = vel * drag;
        if (cur.y < camPos.y - 64.0f) break;
        float nx, ny;
        if (f3W2S(camPos, view, fovY, sx, sy, cur, nx, ny)) {
            if (hasPrev) dl->AddLine(ImVec2(px, py), ImVec2(nx, ny), col, 2.0f);
            px = nx; py = ny; hasPrev = true;
        } else hasPrev = false;
    }
    // 落点标记
    float lx, ly;
    if (f3W2S(camPos, view, fovY, sx, sy, cur, lx, ly))
        dl->AddCircle(ImVec2(lx, ly), 5.0f, col, 16, 2.0f);
}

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
    Entity* camEnt = mc->getCameraEntity();
    if (!camEnt) camEnt = (Entity*)local;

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

    Vec3 camPos(0, 0, 0);
    if (camEnt) {
        camPos = camEnt->getPos();
        camPos.y += g_eyeHeight;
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

    // 区块边界
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    drawChunkBorders(dl, camPos, yaw, pitch, g_espFov * 3.14159265f / 180.0f, sx, sy);

    // 投掷物轨迹（手持物品时预测）
    if (local) {
        Vec3 launch = camPos;
        float sp = 1.5f;  // 投掷初速
        float yr = yaw * 3.14159265f / 180.0f;
        float pr = pitch * 3.14159265f / 180.0f;
        Vec3 vel(-sinf(yr) * cosf(pr) * sp, sinf(pr) * sp, cosf(yr) * cosf(pr) * sp);
        drawTrajectory(dl, camPos, yaw, pitch, g_espFov * 3.14159265f / 180.0f, sx, sy, launch, vel);
    }
}
