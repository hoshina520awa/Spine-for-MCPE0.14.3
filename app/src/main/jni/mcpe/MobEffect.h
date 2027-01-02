#pragma once
#include <string>

class MobEffectInstance;  // 前向声明

class MobEffect {
public:
    static MobEffect** mobEffects;  // _ZN9MobEffect11mMobEffectsE (用 getMobEffectsArr 拿)
    int getId() const;
    int getColor() const;        // _ZNK9MobEffect8getColorEv = *(int*)(this+8)
    bool hasIcon() const;
    static std::string formatDuration(const MobEffectInstance*);
};

class Mob;

class MobEffectInstance {
public:
    int potionId; //0
    int duration; // 4
    int amplifier; // 8
    bool isAmbient; // 13
    bool noCounter; // 14
    bool something; // 15
    MobEffectInstance(int potionId, int duration, int amplifier, bool isAmbient, bool alwaysTrue);

    int getId() const;              // _ZNK17MobEffectInstance5getIdEv
    int getDuration() const;        // _ZNK17MobEffectInstance11getDurationEv
    int getAmplifier() const;       // _ZNK17MobEffectInstance12getAmplifierEv
    bool isEffectVisible() const;   // _ZNK17MobEffectInstance15isEffectVisibleEv
    std::string getDisplayName() const;  // _ZNK17MobEffectInstance14getDisplayNameEv
};

