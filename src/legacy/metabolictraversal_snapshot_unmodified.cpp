#include <Debug.h>
#include <core/Functions.h>
#include <kenshi/CharStats.h>
#include <cstdio>
#include <fstream>
#include <string>
#include <cmath> 

struct ModSettings {
    float idleRate;
    float movePenalty;
    float curve;

    ModSettings() {
        idleRate = 0.5f;
        movePenalty = 2.0f;
        curve = 1.5f;
    }
} g_Settings;

const char* configPath = "./mods/Metabolic Traversal/config.json";

void LoadConfig() {
    std::ifstream file(configPath);
    if (!file.is_open()) {
        DebugLog("config.json NOT FOUND at ./mods/Metabolic Traversal/config.json");
        return;
    }

    std::string line;
    while (std::getline(file, line)) {
        size_t colonPos = line.find(':');
        if (colonPos != std::string::npos) {
            const char* valPtr = line.c_str() + colonPos + 1;
            if (line.find("idle_hunger_rate") != std::string::npos) sscanf_s(valPtr, " %f", &g_Settings.idleRate);
            if (line.find("max_movement_penalty") != std::string::npos) sscanf_s(valPtr, " %f", &g_Settings.movePenalty);
            if (line.find("metabolic_curve") != std::string::npos) sscanf_s(valPtr, " %f", &g_Settings.curve);
        }
    }
    file.close();
    DebugLog("config loaded successfully.");
}

struct LightMovement {
    char pad[0xB4];
    float maxSpeed;      // 0xB4
    float currentSpeed;  // 0xB8
};

struct LightCharacter {
    char pad[0x640];
    LightMovement* movement;
};

float (*calculateHungerMult_orig)(CharStats* _this);

float calculateHungerMult_hook(CharStats* _this) {
    float vanillaMult = calculateHungerMult_orig(_this);

    if (_this && _this->me) {
        LightCharacter* pChar = (LightCharacter*)_this->me;

        if (pChar->movement) {
            float liveSpeed = pChar->movement->currentSpeed;
            float maxSpeed = pChar->movement->maxSpeed;

            float effort = 0.0f;
            if (maxSpeed > 0.1f) {
                effort = liveSpeed / maxSpeed;
            }
            if (effort > 1.0f) effort = 1.0f;

            float baseMetabolism = vanillaMult * g_Settings.idleRate;
            float movementCost = (vanillaMult * g_Settings.movePenalty) * powf(effort, g_Settings.curve);

            return baseMetabolism + movementCost;
        }
    }
    return vanillaMult;
}

__declspec(dllexport) void startPlugin() {
    LoadConfig();

    KenshiLib::AddHook(KenshiLib::GetRealAddress(&CharStats::calculateHungerMult),
        calculateHungerMult_hook,
        &calculateHungerMult_orig);

    DebugLog("hook successfully injected.");
}
