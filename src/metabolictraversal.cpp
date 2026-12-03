#include <Debug.h>
#include <core/Functions.h>
#include <kenshi/CharStats.h>
#include <cstdarg>
#include <cstdio>
#include <cmath>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>
#include <float.h>
#include <locale.h>
#include <stdlib.h>
#include <windows.h>

namespace {

struct ModSettings {
    float idleRate;
    float movePenalty;
    float curve;

    ModSettings() : idleRate(0.35f), movePenalty(6.0f), curve(5.0f) {}
};

struct LightMovement {
    char pad[0xB4];
    float maxSpeed;      // 0xB4
    float currentSpeed;  // 0xB8
};

struct LightCharacter {
    char pad[0x640];
    LightMovement* movement;  // 0x640
};

ModSettings g_settings;
_locale_t g_cLocale = NULL;
int g_anchor = 0;
float (*calculateHungerMult_orig)(CharStats* _this);

void PluginLog(const char* fmt, ...) {
    char msg[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf_s(msg, sizeof(msg), _TRUNCATE, fmt, args);
    va_end(args);

    char line[600];
    sprintf_s(line, sizeof(line), "MetabolicTraversal: %s", msg);
    DebugLog(line);
}

void SkipSpace(const std::string& s, size_t& i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) {
        ++i;
    }
}

bool ParseString(const std::string& s, size_t& i, std::string& out) {
    if (i >= s.size() || s[i] != '"') return false;
    ++i;
    out.clear();
    while (i < s.size() && s[i] != '"') {
        if (s[i] == '\\' && i + 1 < s.size()) ++i;
        out += s[i++];
    }
    if (i >= s.size()) return false;
    ++i;
    return true;
}

bool ParseNumber(const std::string& s, size_t& i, double& out) {
    const char* begin = s.c_str() + i;
    char* end = NULL;
    out = _strtod_l(begin, &end, g_cLocale);
    if (end == begin) return false;
    i += (size_t)(end - begin);
    return true;
}

bool ParseFlatObject(const std::string& s, std::map<std::string, double>& out, size_t& errorPos) {
    size_t i = 0;
    if (s.compare(0, 3, "\xEF\xBB\xBF") == 0) i = 3;
    SkipSpace(s, i);

    if (i >= s.size() || s[i] != '{') {
        errorPos = i;
        return false;
    }
    ++i;
    SkipSpace(s, i);
    if (i < s.size() && s[i] == '}') return true;

    for (;;) {
        std::string key;
        double value = 0.0;

        SkipSpace(s, i);
        if (!ParseString(s, i, key)) { errorPos = i; return false; }
        SkipSpace(s, i);
        if (i >= s.size() || s[i] != ':') { errorPos = i; return false; }
        ++i;
        SkipSpace(s, i);
        if (!ParseNumber(s, i, value)) { errorPos = i; return false; }
        out[key] = value;

        SkipSpace(s, i);
        if (i < s.size() && s[i] == ',') {
            ++i;
            SkipSpace(s, i);
            if (i < s.size() && s[i] == '}') return true;
            continue;
        }
        if (i < s.size() && s[i] == '}') return true;
        errorPos = i;
        return false;
    }
}

bool ReadWholeFile(const std::string& path, std::string& out) {
    std::ifstream file(path.c_str(), std::ios::in | std::ios::binary);
    if (!file.is_open()) return false;
    std::ostringstream buffer;
    buffer << file.rdbuf();
    out = buffer.str();
    return true;
}

std::string GetPluginDirectory() {
    HMODULE module = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)&g_anchor, &module)) {
        return std::string();
    }
    char path[MAX_PATH];
    DWORD length = GetModuleFileNameA(module, path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return std::string();

    std::string dir(path, length);
    size_t slash = dir.find_last_of("\\/");
    if (slash == std::string::npos) return std::string();
    return dir.substr(0, slash + 1);
}

void ApplySetting(const std::map<std::string, double>& values, const char* key, float& target, double minValue) {
    std::map<std::string, double>::const_iterator it = values.find(key);
    if (it == values.end()) return;

    double value = it->second;
    if (!_finite(value) || value < minValue) {
        PluginLog("%s = %g is invalid (minimum %g), keeping %g", key, value, minValue, (double)target);
        return;
    }
    target = (float)value;
}

void LoadConfig() {
    g_cLocale = _create_locale(LC_ALL, "C");
    if (!g_cLocale) {
        PluginLog("could not create parsing locale, using defaults");
        return;
    }

    std::vector<std::string> candidates;
    std::string dir = GetPluginDirectory();
    if (!dir.empty()) candidates.push_back(dir + "config.json");
    candidates.push_back("./mods/Metabolic Traversal/config.json");

    std::string text;
    std::string usedPath;
    for (size_t n = 0; n < candidates.size(); ++n) {
        if (ReadWholeFile(candidates[n], text)) {
            usedPath = candidates[n];
            break;
        }
    }
    if (usedPath.empty()) {
        PluginLog("config.json not found, using defaults");
        return;
    }

    std::map<std::string, double> values;
    size_t errorPos = 0;
    if (!ParseFlatObject(text, values, errorPos)) {
        PluginLog("config parse error at offset %u in %s, using defaults", (unsigned)errorPos, usedPath.c_str());
        return;
    }

    for (std::map<std::string, double>::const_iterator it = values.begin(); it != values.end(); ++it) {
        if (it->first != "idle_hunger_rate" && it->first != "max_movement_penalty" && it->first != "metabolic_curve") {
            PluginLog("unknown config key \"%s\" ignored", it->first.c_str());
        }
    }

    ApplySetting(values, "idle_hunger_rate", g_settings.idleRate, 0.0);
    ApplySetting(values, "max_movement_penalty", g_settings.movePenalty, 0.0);
    ApplySetting(values, "metabolic_curve", g_settings.curve, 1.0);

    PluginLog("config loaded from %s: idle=%g penalty=%g curve=%g", usedPath.c_str(),
              (double)g_settings.idleRate, (double)g_settings.movePenalty, (double)g_settings.curve);
}

float calculateHungerMult_hook(CharStats* _this) {
    float vanillaMult = calculateHungerMult_orig(_this);

    if (!_this || !_this->me) return vanillaMult;

    LightCharacter* character = (LightCharacter*)_this->me;
    if (!character->movement) return vanillaMult;

    float currentSpeed = character->movement->currentSpeed;
    float maxSpeed = character->movement->maxSpeed;

    float effort = 0.0f;
    if (maxSpeed > 0.1f) effort = currentSpeed / maxSpeed;
    if (!(effort >= 0.0f)) effort = 0.0f;
    else if (effort > 1.0f) effort = 1.0f;

    return vanillaMult * (g_settings.idleRate + g_settings.movePenalty * powf(effort, g_settings.curve));
}

}  // namespace

__declspec(dllexport) void startPlugin() {
    LoadConfig();

    KenshiLib::AddHook(KenshiLib::GetRealAddress(&CharStats::calculateHungerMult),
                       calculateHungerMult_hook,
                       &calculateHungerMult_orig);

    PluginLog("hook installed");
}
