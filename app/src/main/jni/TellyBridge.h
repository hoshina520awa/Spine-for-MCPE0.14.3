#pragma once

class LocalPlayer;

// Telly 自动搭桥（核心：放方块 + 防摇摆 + 转头）
// TellyBridgeOnTick 在 MoveInputHandler::tick 之后调用（游戏 tick 内，正确时机）
void TellyBridgeOnTick(LocalPlayer* local);
bool& TellyBridgeGetEnabled();
float TellyBridgeGetForward();  // 前进量（供 _updateMoveVector 覆盖 y）
float TellyBridgeGetStrafe();   // 横移量（供 _updateMoveVector 覆盖 x）
