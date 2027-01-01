#pragma once
#include <android/native_window.h>
#include <android/input.h>

void GL_Hook_Init();
void ScreenHook();
void KeyDisplayHook();
void KeyDisplayLoadConfig();
bool ImGui_HandleInput(AInputEvent *event);