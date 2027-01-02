#pragma once

// ESP（透视）+ 准心变红
void EspLoadConfig();
void EspSaveConfig();
void EspDraw(float dt);      // 每帧绘制（在 ImGui 循环里调用）
void EspDrawPanel();         // 「ESP」选项卡内容
extern float g_espFov;
extern float g_eyeHeight;
