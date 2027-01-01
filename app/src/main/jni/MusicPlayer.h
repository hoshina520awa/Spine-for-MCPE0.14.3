#pragma once

// 音乐播放器（Android MediaPlayer 播放，支持常见格式）
void MusicLoadConfig();
void MusicSaveConfig();
void MusicDrawPanel();        // 「音乐」选项卡内容（文件夹 + 列表）
void MusicDrawPlayer(float dt); // 小窗播放器
void MusicRelease();          // 退出时释放
