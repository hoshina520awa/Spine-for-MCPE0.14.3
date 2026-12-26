#ifndef MODMENU_H
#define MODMENU_H

// 启动时读取配置并应用到内存（需要 Main::baseAddress 已就绪）
void ModLoadConfig();
// 保存当前配置到文件
void ModSaveConfig();
// 绘制 ImGui 的 "Mod" 面板
void ModDrawUI();
// 钩挂 Mob::setSprinting 实现强制疾跑（JNI_OnLoad 调用）
void ModHookSprint();
void ModHookBobHurt();

#endif
