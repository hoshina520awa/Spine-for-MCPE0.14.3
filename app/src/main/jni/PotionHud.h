#pragma once

// 药水效果 HUD：每个效果一个面板（可调透明度/颜色/炫彩）
void PotionHudDraw();
bool& PotionHudGetVisible();
bool& PotionHudGetRainbow();   // 面板炫彩
float& PotionHudGetOpacity();  // 面板透明度 0~1
float& PotionHudGetColorR();
float& PotionHudGetColorG();
float& PotionHudGetColorB();
