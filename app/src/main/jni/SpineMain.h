#ifndef SPINEMAIN_H
#define SPINEMAIN_H

#include <string>
#include <vector>

// 日志函数（在 main.cpp 中定义，写入 logcat + /storage/emulated/0/games/com.mojang/spine_debug.txt）
void AddLog(const char* format, ...);

// ===== 状态 =====
// 是否已成功加载一个 Spine 骨骼
bool SpineIsLoaded();
// 当前加载的文件夹
const std::string& SpineLoadedFolder();
// 当前播放的动画名
const std::string& SpineAnimName();

// 动画列表 + 切换
std::vector<std::string> SpineGetAnimations();
void SpineSetAnimation(const std::string& name);

// ===== 配置持久化 / 自动加载 =====
void SpineLoadConfig();      // 启动时读取配置（无 GL 依赖）
void SpineSaveConfig();      // 保存当前配置到文件
void SpineProcessAutoLoad(); // 每帧调用：若有待加载项则加载（需要 GL 上下文）

// ===== 加载 / 释放 =====
// 从指定文件夹加载 Spine 资源（.skel 或 .json + .atlas + 贴图）。
// 必须在 GL 上下文有效的线程调用（内部会创建纹理）。
bool SpineLoadFromFolder(const std::string& folder);
// 释放已加载的 Spine 资源
void SpineUnload();

// ===== 渲染 =====
// 更新动画并按屏幕尺寸绘制。需要 GL 上下文。
void SpineRender(int screenW, int screenH, float delta);

// ===== 标题页天空盒替换 =====
// 在 JNI_OnLoad 时调用：钩挂 CubemapBackgroundScreen::renderCubemap，
// 让 Spine 动画代替标题页旋转天空盒（开始菜单按钮仍会画在上面）。
void SpineHookTitleScreen();

// ===== 开关（供 ImGui 读写）=====
extern bool g_spineEnabled;   // 总开关：是否绘制 Spine
extern bool g_replaceSkybox;  // 是否真的替换天空盒（true=不画原天空盒；false=保留天空盒并在其上叠加）
extern float g_spineScaleMul; // 在自动适配基础上的额外缩放倍数
extern float g_spineOffsetX;  // 水平偏移（屏幕宽度比例，正数右移）
extern float g_spineOffsetY;  // 竖直偏移（屏幕高度比例，正数上移）
extern bool  g_spineFullscreen; // 是否全屏（cover 铺满；关掉则 contain 居中）

// ===== 文件夹浏览 =====
// 列出 path 下的子目录（跳过 . / .. / 隐藏目录），按名字排序，存入 out。
// 返回 false 表示无法打开该目录。
bool SpineListSubdirs(const std::string& path, std::vector<std::string>& out);
// 判断文件夹内是否同时含有骨架文件（.skel/.json）和图集（.atlas）
bool SpineFolderHasSpine(const std::string& folder);

#endif // SPINEMAIN_H
