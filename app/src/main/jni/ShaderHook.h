#pragma once

// 光影开关 + hook readAssetFile 实现
void ShaderHook();           // 安装 hook（JNI_OnLoad 调用）
void ShaderLoadConfig();     // 读配置
void ShaderSaveConfig();     // 存配置
bool& ShaderGetEnabled();    // 获取开关
