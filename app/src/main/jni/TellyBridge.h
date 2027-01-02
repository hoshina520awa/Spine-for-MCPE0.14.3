#pragma once

// Telly 自动搭桥（核心移植：开关 + 自动放方块 + 防摇摆 + 自适应瞄准）
void TellyBridgeHook();       // 安装 hook（目前复用 KeyDisplay 的 MoveInputHandler::tick）
void TellyBridgeTick();       // 每帧逻辑（在 ImGui draw 里调用）
bool& TellyBridgeGetEnabled();
float TellyBridgeGetForward(); // 移动注入：前进
float TellyBridgeGetStrafe();  // 移动注入：横移（防摇摆）
