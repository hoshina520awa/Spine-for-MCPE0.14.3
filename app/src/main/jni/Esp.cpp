#include "Esp.h"
#include "main.h"
#include "SpineMain.h"
#include "mcpe/MinecraftGame.h"
#include "mcpe/Level.h"
#include "mcpe/Entity.h"
#include "mcpe/Player.h"
#include "mcpe/LocalPlayer.h"
#include "mcpe/Minecraft.h"
#include "mcpe/HitResult.h"
#include "mcpe/Mob.h"
#include "mcpe/Vec.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <cmath>
#include "imgui.h"

extern int imgui_Width;
extern int g_lmbCps;
extern int g_rmbCps;
extern int imgui_Height;

// ============ 配置 ============
static bool g_espOn = true;
static bool g_crosshairOn = true;
static float g_espRange = 200.0f;   // 最大显示距离
static bool g_espBox = true;        // 画框
static bool g_espName = true;       // 画名字
static float g_attackRange = 4.5f;  // 攻击距离
static float g_nearRange = 6.0f;    // 靠近显示面板的距离
static float g_espFov = 60.0f;      // 视野角（可调）
static float g_eyeHeight = 1.62f;   // 眼睛高度（可调）
static bool g_aimAssist = true;
static float g_aimStrength = 0.12f;   // 辅瞄幅度（小）
static float g_aimAngle = 14.0f;      // 辅瞄触发角度（度）
static float g_aimRange = 20.0f;      // 辅瞄触发距离

static const char* kEspCfg = "/storage/emulated/0/games/com.mojang/esp_config.txt";
static void espLoadCfg() {
    FILE* f = fopen(kEspCfg, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (strncmp(line, "esp=", 4) == 0) g_espOn = (atoi(line + 4) != 0);
        else if (strncmp(line, "cross=", 6) == 0) g_crosshairOn = (atoi(line + 6) != 0);
        else if (strncmp(line, "range=", 6) == 0) g_espRange = (float)atof(line + 6);
        else if (strncmp(line, "box=", 4) == 0) g_espBox = (atoi(line + 4) != 0);
        else if (strncmp(line, "name=", 5) == 0) g_espName = (atoi(line + 5) != 0);
        else if (strncmp(line, "arange=", 7) == 0) g_attackRange = (float)atof(line + 7);
        else if (strncmp(line, "fov=", 4) == 0) g_espFov = (float)atof(line + 4);
        else if (strncmp(line, "eye=", 4) == 0) g_eyeHeight = (float)atof(line + 4);
        else if (strncmp(line, "aim=", 4) == 0) g_aimAssist = (atoi(line + 4) != 0);
        else if (strncmp(line, "aimstr=", 7) == 0) g_aimStrength = (float)atof(line + 7);
        else if (strncmp(line, "aimang=", 7) == 0) g_aimAngle = (float)atof(line + 7);
        else if (strncmp(line, "aimrange=", 9) == 0) g_aimRange = (float)atof(line + 9);
    }
    fclose(f);
}
static void espSaveCfg() {
    FILE* f = fopen(kEspCfg, "w");
    if (!f) return;
    fprintf(f, "esp=%d\ncross=%d\nrange=%f\nbox=%d\nname=%d\narange=%f\nfov=%f\neye=%f\n",
        g_espOn ? 1 : 0, g_crosshairOn ? 1 : 0, g_espRange, g_espBox ? 1 : 0, g_espName ? 1 : 0,
        g_attackRange, g_espFov, g_eyeHeight);
    fprintf(f, "aim=%d\naimstr=%f\naimang=%f\naimrange=%f\n",
        g_aimAssist ? 1 : 0, g_aimStrength, g_aimAngle, g_aimRange);
    fclose(f);
}

void EspLoadConfig() { espLoadCfg(); }
void EspSaveConfig() { espSaveCfg(); }

// ============ 工具 ============
static Vec3 cross(const Vec3& a, const Vec3& b) {
    return Vec3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static Vec3 norm(const Vec3& v) {
    float l = v.length();
    return l > 0.0001f ? Vec3(v.x / l, v.y / l, v.z / l) : Vec3(0, 0, 0);
}

// 世界坐标 → 屏幕坐标。返回 false 表示在身后（不可见）
static bool worldToScreen(const Vec3& camPos, const Vec3& view, float fovY, float sx, float sy, const Vec3& wp, float& outX, float& outY) {
    Vec3 right = norm(cross(view, Vec3(0, 1, 0)));
    Vec3 up = cross(right, view);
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

// 收集玩家（排除本地玩家）
static void collectPlayers(std::vector<Entity*>& out, Entity* local) {
    MinecraftClient* mc = MinecraftClient::getInstance();
    if (!mc) return;
    Minecraft* server = mc->getServer();
    if (!server) return;
    Level* level = server->getLevel();
    if (!level) return;
    Player** begin = *(Player***)((uintptr_t)level + 12);
    Player** end = *(Player***)((uintptr_t)level + 16);
    for (Player** it = begin; it != end; ++it) {
        Player* p = *it;
        if (!p) continue;
        if ((Entity*)p == local) continue;
        out.push_back((Entity*)p);
    }
}

// ============ 辅瞄（幅度小，世界坐标计算，不依赖屏幕投影）============
static float wrapDeg(float a) {
    a = fmodf(a, 360.0f);
    if (a > 180.0f) a -= 360.0f;
    if (a < -180.0f) a += 360.0f;
    return a;
}

static void aimAssist() {
    if (!g_aimAssist) return;
    MinecraftClient* mc = MinecraftClient::getInstance();
    if (!mc) return;
    LocalPlayer* local = mc->getLocalPlayer();
    if (!local) return;
    Vec3 ppos = local->getPos();
    ppos.y += 1.62f;
    float pyaw = local->yaw, ppitch = local->pitch;  // 度

    std::vector<Entity*> players;
    collectPlayers(players, (Entity*)local);
    float bestAng = g_aimAngle;
    float bestDyaw = 0.0f, bestDpitch = 0.0f;
    bool found = false;
    for (size_t i = 0; i < players.size(); i++) {
        Entity* e = players[i];
        Vec3 ep = e->getPos();
        ep.y += 1.0f;
        Vec3 dir = ep - ppos;
        float dist = dir.length();
        if (dist > g_aimRange) continue;
        float tyaw = atan2f(-dir.x, dir.z) * 180.0f / 3.14159265f;
        float tpitch = -atan2f(dir.y, sqrtf(dir.x * dir.x + dir.z * dir.z)) * 180.0f / 3.14159265f;
        float dyaw = wrapDeg(tyaw - pyaw);
        float dpitch = tpitch - ppitch;
        float ang = sqrtf(dyaw * dyaw + dpitch * dpitch);
        if (ang < bestAng) {
            bestAng = ang;
            bestDyaw = dyaw;
            bestDpitch = dpitch;
            found = true;
        }
    }
    if (found) {
        local->yaw += bestDyaw * g_aimStrength;
        local->pitch += bestDpitch * g_aimStrength;
    }
}

// ============ 每帧绘制 ============
void EspDraw(float dt) {
    (void)dt;
    MinecraftClient* mc = MinecraftClient::getInstance();
    if (!mc) return;
    Minecraft* server = mc->getServer();
    if (!server) return;
    Level* level = server->getLevel();
    if (!level) return;
    LocalPlayer* local = mc->getLocalPlayer();
    if (!local) return;

    aimAssist();  // 辅瞄

    float sx = (float)imgui_Width, sy = (float)imgui_Height;
    if (sx <= 0 || sy <= 0) return;
    ImDrawList* dl = ImGui::GetForegroundDrawList();

    // ===== 准心变红 =====
    if (g_crosshairOn) {
        HitResult const& hr = level->getHitResult();
        bool targeting = false;
        if (hr.entity != nullptr) {
            Vec3 pp = local->getPos();
            Vec3 ep = hr.entity->getPos();
            float dist = (ep - pp).length();
            if (dist <= g_attackRange) targeting = true;
        }
        if (targeting) {
            float cx = sx * 0.5f, cy = sy * 0.5f;
            float gap = 4.0f, len = 13.0f;
            ImU32 red = ImGui::GetColorU32(ImVec4(1, 0, 0, 1));
            dl->AddLine(ImVec2(cx, cy - gap - len), ImVec2(cx, cy - gap), red, 3.0f);
            dl->AddLine(ImVec2(cx, cy + gap), ImVec2(cx, cy + gap + len), red, 3.0f);
            dl->AddLine(ImVec2(cx - gap - len, cy), ImVec2(cx - gap, cy), red, 3.0f);
            dl->AddLine(ImVec2(cx + gap, cy), ImVec2(cx + gap + len, cy), red, 3.0f);
            dl->AddCircle(ImVec2(cx, cy), 15.0f, red, 24, 2.5f);
        }
    }

    // ===== ESP（透视）=====
    if (!g_espOn) return;
    Entity* camEnt = mc->getCameraEntity();
    if (!camEnt) camEnt = (Entity*)local;
    Vec3 camPos = camEnt->getPos();
    camPos.y += g_eyeHeight;  // 眼睛高度
    float rawYaw = camEnt->yaw, rawPitch = camEnt->pitch;
    float yaw = rawYaw * 3.14159265f / 180.0f;     // 可能存的是角度，转弧度
    float pitch = rawPitch * 3.14159265f / 180.0f;
    Vec3 view(sinf(yaw) * cosf(pitch), sinf(pitch), cosf(yaw) * cosf(pitch));
    static double s_lastLog = -10.0;
    if (ImGui::GetTime() - s_lastLog > 2.0) {
        s_lastLog = ImGui::GetTime();
        AddLog("[ESP] yaw=%.2f pitch=%.2f camPos=(%.1f,%.1f,%.1f)", rawYaw, rawPitch, camPos.x, camPos.y, camPos.z);
    }
    float fovY = g_espFov * 3.14159265f / 180.0f;

    std::vector<Entity*> players;
    collectPlayers(players, (Entity*)local);
    for (size_t i = 0; i < players.size(); i++) {
        Entity* e = players[i];
        Vec3 feet = e->getPos();
        float dist = (feet - camPos).length();
        if (dist > g_espRange) continue;
        Vec3 head = feet; head.y += 2.0f;

        float fx, fy, hx, hy;
        if (!worldToScreen(camPos, view, fovY, sx, sy, feet, fx, fy)) continue;
        if (!worldToScreen(camPos, view, fovY, sx, sy, head, hx, hy)) continue;

        float boxH = fy - hy;           // 高度（屏幕像素）
        float boxW = boxH * 0.5f;       // 宽度约为高度一半
        float halfW = boxW * 0.5f;
        float hue = fmodf((float)ImGui::GetTime() * 0.35f + (float)i * 0.13f, 1.0f);
        float cr, cg, cb;
        ImGui::ColorConvertHSVtoRGB(hue, 0.95f, 1.0f, cr, cg, cb);
        ImU32 col = ImGui::ColorConvertFloat4ToU32(ImVec4(cr, cg, cb, 0.95f));  // 炫彩

        bool near = (dist <= g_nearRange);
        if (near) {
            // 靠近：只画面板（不画框和名字）
            Mob* m = (Mob*)e;
            int hp = m->getHealth(), maxHp = m->getMaxHealth();
            std::string nameStr2;
            std::string* nt2 = e->getNameTag();
            if (nt2 && !nt2->empty()) nameStr2 = *nt2;
            else nameStr2 = Entity::getEntityName((EntityType)e->getTypeId());
            char l1[64], l2[96];
            snprintf(l1, sizeof(l1), "%s", nameStr2.c_str());
            snprintf(l2, sizeof(l2), "HP %d/%d  LMB %d  RMB %d", hp, maxHp, g_lmbCps, g_rmbCps);
            ImVec2 t1 = ImGui::CalcTextSize(l1);
            ImVec2 t2 = ImGui::CalcTextSize(l2);
            float pw2 = (t1.x > t2.x ? t1.x : t2.x) + 22.0f;
            ImVec2 pmin(hx - pw2 * 0.5f, hy - 68.0f);
            ImVec2 pmax(hx + pw2 * 0.5f, hy - 6.0f);
            dl->AddRectFilled(pmin, pmax, ImGui::GetColorU32(ImVec4(0, 0, 0, 0.85f)), 7.0f);
            dl->AddRect(pmin, pmax, col, 7.0f, 0, 2.0f);
            dl->AddText(ImVec2(pmin.x + 12, pmin.y + 9), ImGui::GetColorU32(ImVec4(1, 1, 1, 1)), l1);
            dl->AddText(ImVec2(pmin.x + 12, pmin.y + 33), ImGui::GetColorU32(ImVec4(0.7f, 0.95f, 1, 1)), l2);
        } else {
            // 远处：画框 + 名字
            if (g_espBox) {
                ImVec2 tl(hx - halfW, hy), br(hx + halfW, fy);
                dl->AddRect(tl, br, col, 0.0f, 0, 1.5f);
            }
            if (g_espName) {
                std::string nameStr;
                std::string* nt = e->getNameTag();
                if (nt && !nt->empty()) nameStr = *nt;
                else nameStr = Entity::getEntityName((EntityType)e->getTypeId());
                const char* name = nameStr.c_str();
                ImVec2 ts = ImGui::CalcTextSize(name);
                dl->AddText(ImVec2(hx - ts.x * 0.5f, hy - ts.y - 2.0f), col, name);
            }
        }
    }
}

// ============ 配置面板 ============
void EspDrawPanel() {
    ImGui::TextColored(ImVec4(0.5f, 0.9f, 1.0f, 1.0f), "ESP / 准心");
    ImGui::Separator();
    bool changed = false;
    changed |= ImGui::Checkbox("ESP 透视", &g_espOn);
    changed |= ImGui::Checkbox("准心变红", &g_crosshairOn);
    changed |= ImGui::Checkbox("画框", &g_espBox);
    changed |= ImGui::Checkbox("画名字", &g_espName);
    changed |= ImGui::SliderFloat("ESP 距离", &g_espRange, 10.0f, 400.0f, "%.0f");
    changed |= ImGui::SliderFloat("攻击距离", &g_attackRange, 2.0f, 8.0f, "%.1f");
    changed |= ImGui::SliderFloat("ESP视野角", &g_espFov, 30.0f, 110.0f, "%.0f");
    changed |= ImGui::SliderFloat("眼睛高度", &g_eyeHeight, 1.0f, 2.2f, "%.2f");
    ImGui::Separator();
    changed |= ImGui::Checkbox("辅瞄", &g_aimAssist);
    changed |= ImGui::SliderFloat("辅瞄幅度", &g_aimStrength, 0.02f, 0.4f, "%.2f");
    changed |= ImGui::SliderFloat("辅瞄角度", &g_aimAngle, 3.0f, 30.0f, "%.0f");
    changed |= ImGui::SliderFloat("辅瞄距离", &g_aimRange, 5.0f, 40.0f, "%.0f");
    if (changed) espSaveCfg();
}
