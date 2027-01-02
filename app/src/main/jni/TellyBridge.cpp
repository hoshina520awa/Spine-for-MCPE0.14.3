#include "TellyBridge.h"
#include "main.h"
#include "SpineMain.h"
#include "mcpe/MinecraftGame.h"
#include "mcpe/Minecraft.h"
#include "mcpe/LocalPlayer.h"
#include "mcpe/Player.h"
#include "mcpe/GameMode.h"
#include "mcpe/BlockPos.h"
#include "mcpe/BlockSource.h"
#include "mcpe/Entity.h"
#include <cmath>
#include <cstdio>

static bool g_enabled = false;
bool& TellyBridgeGetEnabled() { return g_enabled; }

static float g_forward = 0.0f;
static float g_strafe = 0.0f;
float TellyBridgeGetForward() { return g_forward; }
float TellyBridgeGetStrafe() { return g_strafe; }

static bool g_initialized = false;
static int g_travelX = 0, g_travelZ = 0;
static double g_lane = 0.0;
static float g_baseYaw = 0.0f;
static float g_yawOffset = 0.0f;
static bool g_tapUsed = false;
static int g_placeCooldown = 0;
static const double PI = 3.14159265358979;

static void placeBlock(LocalPlayer* local, MinecraftClient* mc) {
    Vec3 pos = local->getPos();
    int bx, by, bz;
    if (g_travelX != 0) {
        bx = (int)floorf(pos.x) + g_travelX;
        bz = (int)roundf((float)g_lane);
    } else {
        bx = (int)roundf((float)g_lane);
        bz = (int)floorf(pos.z) + g_travelZ;
    }
    by = (int)floorf(pos.y) - 1;

    BlockSource* region = local->getRegion();
    if (region && region->getBlockID(bx, by, bz).id != 0) return;  // 不是空气跳过

    GameMode* gm = mc->getServer() ? mc->getServer()->getGameMode() : nullptr;
    if (!gm) return;
    gm->buildBlock(*local, BlockPos(bx, by, bz), 0);
}

void TellyBridgeOnTick(LocalPlayer* local) {
    if (!g_enabled) {
        g_initialized = false;
        g_forward = 0.0f;
        g_strafe = 0.0f;
        return;
    }
    if (!local) return;
    MinecraftClient* mc = MinecraftClient::getInstance();
    if (!mc) return;

    Vec3 pos = local->getPos();
    float yaw = local->yaw;

    // 初始化：方向 + 车道
    if (!g_initialized) {
        double rad = yaw * PI / 180.0;
        double rawX = sin(rad) - cos(rad);
        double rawZ = -cos(rad) - sin(rad);
        if (fabs(rawX) >= fabs(rawZ)) { g_travelX = rawX >= 0 ? 1 : -1; g_travelZ = 0; }
        else { g_travelX = 0; g_travelZ = rawZ >= 0 ? 1 : -1; }
        g_baseYaw = yaw;
        g_lane = g_travelX != 0 ? pos.z : pos.x;
        g_yawOffset = 0.0f;
        g_tapUsed = false;
        g_initialized = true;
        AddLog("[Telly] 开始 dir=(%d,%d) lane=%.2f", g_travelX, g_travelZ, g_lane);
    }

    // 读速度（字段直读，避开 getVelocity 的 SRet）
    float vx = *(float*)((char*)local + 44);
    float vz = *(float*)((char*)local + 52);

    // ===== 防摇摆（保持车道） =====
    double lanePos = g_travelX != 0 ? pos.z : pos.x;
    double laneVel = g_travelX != 0 ? vz : vx;
    double error = g_lane - lanePos;
    g_strafe = 0.0f;

    if (fabs(error) < 0.015 && fabs(laneVel) < 0.008) {
        g_tapUsed = false;
        g_yawOffset *= 0.65f;
        if (fabs(g_yawOffset) < 0.03f) g_yawOffset = 0.0f;
    } else {
        double desiredLaneVel = error * 0.42 - laneVel * 0.78;
        if (desiredLaneVel > 0.16) desiredLaneVel = 0.16;
        if (desiredLaneVel < -0.16) desiredLaneVel = -0.16;
        double velCorr = desiredLaneVel - laneVel;

        double rad = yaw * PI / 180.0;
        double s = sin(rad), c = cos(rad);
        // forward=1, strafe=0（前进时）
        double yawLaneDeriv = g_travelX != 0 ? -1.0 * s : -1.0 * c;
        double desiredYawOffset = 0.0;
        if (fabs(yawLaneDeriv) >= 0.12)
            desiredYawOffset = velCorr * 0.55 / yawLaneDeriv * 180.0 / PI;
        if (desiredYawOffset > 2.25) desiredYawOffset = 2.25;
        if (desiredYawOffset < -2.25) desiredYawOffset = -2.25;
        g_yawOffset = g_yawOffset * 0.6f + (float)desiredYawOffset * 0.4f;

        double strafeLaneAxis = g_travelX != 0 ? s : c;
        bool tapHelps = fabs(strafeLaneAxis) >= 0.20 && velCorr * strafeLaneAxis > 0.0;
        if (tapHelps && !g_tapUsed && fabs(velCorr) >= 0.03) {
            g_tapUsed = true;
            g_strafe = (strafeLaneAxis > 0 ? 1.0f : -1.0f);
        }
    }

    // ===== 转头 + 前进 =====
    g_forward = 1.0f;
    local->yaw = g_baseYaw + g_yawOffset;
    local->pitch = 74.5f;
    // 同步 prev 值，避免渲染插值拉回
    *(float*)((char*)local + 68) = local->yaw;    // prevYaw
    *(float*)((char*)local + 64) = local->pitch;  // prevPitch

    // ===== 放方块 =====
    if (g_placeCooldown <= 0) {
        placeBlock(local, mc);
        g_placeCooldown = 3;
    } else {
        g_placeCooldown--;
    }
}
