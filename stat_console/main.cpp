/*
 * NFSMW Stat Console — ImGui ASI overlay for Need for Speed: Most Wanted.
 *
 * Press F11 to show or hide the overlay. Attribute edits intentionally use
 * Collection::GetData and therefore affect vehicles spawned after a change.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>

#include <nfsmw_sdk/nfsmw_sdk.h>
#include <nfsmw_sdk/d3d9_hooks.h>

#include <imgui.h>
#include <backends/imgui_impl_dx9.h>
#include <backends/imgui_impl_win32.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
    HWND window, UINT message, WPARAM wParam, LPARAM lParam);

NFSMW_PLUGIN_DECLARE("NFSMW Stat Console", "2.0.0", "darianmalachaithor-max")

namespace {

constexpr int kTorqueCurvePoints = 9;
constexpr float kEpsilon = 0.0001f;

struct AxlePair {
    float front;
    float rear;
};

struct RefSpec {
    uint32_t classKey;
    uint32_t collKey;
    void *ptr;
};

struct Vehicle {
    std::string name;
    nfsmw_Collection *pvehicle = nullptr;
    nfsmw_Collection *engine = nullptr;
    nfsmw_Collection *tires = nullptr;
    nfsmw_Collection *transmission = nullptr;
    nfsmw_Collection *damage = nullptr;
};

bool IsReadable(const void *pointer, size_t bytes) {
    return pointer && !IsBadReadPtr(pointer, bytes);
}

bool IsWritable(void *pointer, size_t bytes) {
    return pointer && !IsBadWritePtr(pointer, bytes);
}

uint32_t Key(const char *value) {
    return nfsmw::bchunk_local(value);
}

nfsmw_Collection *Find(const char *category, const char *name) {
    return nfsmw_find_collection(category, name);
}

void *Attribute(nfsmw_Collection *collection, const char *name, int index = 0) {
    return collection
        ? nfsmw_collection_get_data(collection, Key(name), index)
        : nullptr;
}

nfsmw_Collection *Linked(nfsmw_Collection *vehicle, const char *attribute) {
    const RefSpec *reference = static_cast<const RefSpec *>(
        Attribute(vehicle, attribute));
    if (!IsReadable(reference, sizeof(RefSpec)) ||
        !reference->classKey || !reference->collKey)
        return nullptr;

    using FindFn = nfsmw_Collection *(NFSMW_CDECL *)(uint32_t, uint32_t);
    return reinterpret_cast<FindFn>(NFSMW_FN_FindCollection)(
        reference->classKey, reference->collKey);
}

float *WritableFloat(nfsmw_Collection *collection, const char *attribute,
                     int index = 0) {
    float *value = static_cast<float *>(Attribute(collection, attribute, index));
    return IsWritable(value, sizeof(float)) ? value : nullptr;
}

bool LoadVehicle(const std::string &name, Vehicle &vehicle) {
    Vehicle loaded;
    loaded.name = name;
    loaded.pvehicle = Find("pvehicle", name.c_str());
    if (!loaded.pvehicle)
        return false;

    loaded.engine = Linked(loaded.pvehicle, "engine");
    loaded.tires = Linked(loaded.pvehicle, "tires");
    loaded.transmission = Linked(loaded.pvehicle, "transmission");
    loaded.damage = Linked(loaded.pvehicle, "damagespecs");
    vehicle = loaded;
    return true;
}

bool GetAcceleration(Vehicle &vehicle, float &out) {
    float peak = 0.0f;
    bool found = false;
    for (int index = 0; index < kTorqueCurvePoints; ++index) {
        float *value = static_cast<float *>(Attribute(vehicle.engine, "TORQUE", index));
        if (!IsReadable(value, sizeof(float)) || !std::isfinite(*value))
            continue;
        peak = std::fmax(peak, *value);
        found = true;
    }
    out = peak;
    return found && peak > kEpsilon;
}

bool SetAcceleration(Vehicle &vehicle, float target) {
    if (!std::isfinite(target) || target <= kEpsilon)
        return false;

    float peak = 0.0f;
    if (!GetAcceleration(vehicle, peak))
        return false;

    const float scale = target / peak;
    std::vector<float *> points;
    std::vector<float> changedValues;
    points.reserve(kTorqueCurvePoints);
    changedValues.reserve(kTorqueCurvePoints);
    for (int index = 0; index < kTorqueCurvePoints; ++index) {
        float *value = static_cast<float *>(Attribute(vehicle.engine, "TORQUE", index));
        if (!value)
            continue;
        if (!IsReadable(value, sizeof(float)) ||
            !IsWritable(value, sizeof(float)) ||
            !std::isfinite(*value))
            return false;
        const float changed = *value * scale;
        if (!std::isfinite(changed))
            return false;
        points.push_back(value);
        changedValues.push_back(changed);
    }
    if (points.empty())
        return false;

    for (size_t index = 0; index < points.size(); ++index)
        *points[index] = changedValues[index];
    return true;
}

bool GetGrip(Vehicle &vehicle, float &out) {
    AxlePair *grip = static_cast<AxlePair *>(
        Attribute(vehicle.tires, "STATIC_GRIP"));
    if (!IsReadable(grip, sizeof(AxlePair)) ||
        !std::isfinite(grip->front) || !std::isfinite(grip->rear))
        return false;
    out = (grip->front + grip->rear) * 0.5f;
    return true;
}

bool SetGrip(Vehicle &vehicle, float target) {
    if (!std::isfinite(target))
        return false;

    float current = 0.0f;
    if (!GetGrip(vehicle, current))
        return false;

    AxlePair *staticGrip = static_cast<AxlePair *>(
        Attribute(vehicle.tires, "STATIC_GRIP"));
    AxlePair *dynamicGrip = static_cast<AxlePair *>(
        Attribute(vehicle.tires, "DYNAMIC_GRIP"));
    if (!IsWritable(staticGrip, sizeof(AxlePair)) ||
        !std::isfinite(staticGrip->front) || !std::isfinite(staticGrip->rear))
        return false;
    if (dynamicGrip &&
        (!IsWritable(dynamicGrip, sizeof(AxlePair)) ||
         !std::isfinite(dynamicGrip->front) ||
         !std::isfinite(dynamicGrip->rear)))
        return false;

    const float delta = target - current;
    const float staticFront = staticGrip->front + delta;
    const float staticRear = staticGrip->rear + delta;
    const float dynamicFront = dynamicGrip
        ? dynamicGrip->front + delta : 0.0f;
    const float dynamicRear = dynamicGrip
        ? dynamicGrip->rear + delta : 0.0f;
    if (!std::isfinite(staticFront) || !std::isfinite(staticRear) ||
        (dynamicGrip &&
         (!std::isfinite(dynamicFront) || !std::isfinite(dynamicRear))))
        return false;

    staticGrip->front = staticFront;
    staticGrip->rear = staticRear;
    if (dynamicGrip) {
        dynamicGrip->front = dynamicFront;
        dynamicGrip->rear = dynamicRear;
    }
    return true;
}

bool GetScalar(nfsmw_Collection *collection, const char *attribute, float &out) {
    float *value = static_cast<float *>(Attribute(collection, attribute));
    if (!IsReadable(value, sizeof(float)) || !std::isfinite(*value))
        return false;
    out = *value;
    return true;
}

bool SetScalar(nfsmw_Collection *collection, const char *attribute, float value) {
    if (!std::isfinite(value))
        return false;
    float *pointer = WritableFloat(collection, attribute);
    if (!pointer)
        return false;
    *pointer = value;
    return true;
}

struct Stat {
    const char *id;
    const char *label;
    bool (*get)(Vehicle &, float &);
    bool (*set)(Vehicle &, float);
};

const Stat kStats[] = {
    {"mass", "Mass", [](Vehicle &vehicle, float &out) {
         return GetScalar(vehicle.pvehicle, "MASS", out);
     }, [](Vehicle &vehicle, float value) {
         return SetScalar(vehicle.pvehicle, "MASS", value);
     }},
    {"acceleration", "Peak torque / acceleration",
     GetAcceleration, SetAcceleration},
    {"grip", "Average static grip", GetGrip, SetGrip},
    {"steering", "Steering / turn", [](Vehicle &vehicle, float &out) {
         return GetScalar(vehicle.tires, "STEERING", out);
     }, [](Vehicle &vehicle, float value) {
         return SetScalar(vehicle.tires, "STEERING", value);
     }},
    {"final_gear", "Final gear ratio", [](Vehicle &vehicle, float &out) {
         return GetScalar(vehicle.transmission, "FINAL_GEAR", out);
     }, [](Vehicle &vehicle, float value) {
         return SetScalar(vehicle.transmission, "FINAL_GEAR", value);
     }},
};

constexpr size_t kStatCount = sizeof(kStats) / sizeof(kStats[0]);

const char *const kCopVehicles[] = {
    "copmidsize", "copsport", "copsporthench", "copsuv", "copsuvl",
    "copsuvpatrol", "copcross", "copgto", "copghost", "copsportghost",
    "copgtoghost", "cop1", "copheli",
};

struct StatEdit {
    float value = 0.0f;
    float delta = 0.0f;
    bool available = false;
};

struct StatusMessage {
    std::string text = "Press F11 to toggle the overlay.";
    bool error = false;
};

Vehicle gPlayer;
std::vector<Vehicle> gCops;
StatEdit gPlayerEdits[kStatCount];
char gVehicleName[128] = {};
StatusMessage gStatus;
float gCopMassDelta = 0.0f;
float gCopHealthDelta = 0.0f;
float gTrafficDensity = 1.0f;
bool gDisableTraffic = false;
bool gDisableCops = false;

bool gVisible = false;
bool gF11Down = false;
bool gImGuiInitialized = false;
bool gWindowHooked = false;
volatile LONG gShuttingDown = 0;
HWND gWindow = nullptr;
WNDPROC gOriginalWndProc = nullptr;
IDirect3DDevice9 *gDevice = nullptr;

void SetStatus(const char *message, bool error = false) {
    gStatus.text = message ? message : "";
    gStatus.error = error;
}

void SetStatus(std::string message, bool error = false) {
    gStatus.text = std::move(message);
    gStatus.error = error;
}

std::string VehicleNameFromGame() {
    const char *name = *NFSMW_PTR_AT(
        NFSMW_GLOBAL_SkipFEPlayerCar, const char *);
    if (IsReadable(name, 1) && *name)
        return name;
    return {};
}

bool ScanPlayer(const char *overrideName) {
    std::string name = overrideName ? overrideName : "";
    if (name.empty())
        name = VehicleNameFromGame();
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char character) {
                       return static_cast<char>(std::tolower(character));
                   });
    if (name.empty()) {
        SetStatus("No player vehicle is known. Enter a collection name and scan.",
                  true);
        return false;
    }

    Vehicle candidate;
    if (!LoadVehicle(name, candidate)) {
        SetStatus("Vehicle '" + name +
                  "' was not found. The vault may not be loaded yet.", true);
        return false;
    }

    gPlayer = candidate;
    std::snprintf(gVehicleName, sizeof(gVehicleName), "%s", name.c_str());
    int available = 0;
    for (size_t index = 0; index < kStatCount; ++index) {
        gPlayerEdits[index].available =
            kStats[index].get(gPlayer, gPlayerEdits[index].value);
        gPlayerEdits[index].delta = 0.0f;
        available += gPlayerEdits[index].available ? 1 : 0;
    }

    char message[192];
    std::snprintf(message, sizeof(message),
                  "Loaded %s (%d of %d stats available).",
                  name.c_str(), available, static_cast<int>(kStatCount));
    SetStatus(message);
    return true;
}

void ApplyPlayerStat(size_t index, bool asDelta) {
    if (index >= kStatCount || !gPlayer.pvehicle) {
        SetStatus("Scan a player vehicle first.", true);
        return;
    }
    if (!gPlayerEdits[index].available) {
        SetStatus("That stat is unavailable on the loaded vehicle.", true);
        return;
    }

    float current = 0.0f;
    if (!kStats[index].get(gPlayer, current)) {
        SetStatus("The stat could no longer be read safely.", true);
        return;
    }

    const float requested = asDelta
        ? current + gPlayerEdits[index].delta
        : gPlayerEdits[index].value;
    if (!std::isfinite(requested)) {
        SetStatus("Enter a finite numeric value.", true);
        return;
    }
    if (!kStats[index].set(gPlayer, requested)) {
        SetStatus("The stat could not be written safely.", true);
        return;
    }

    float applied = requested;
    if (!kStats[index].get(gPlayer, applied))
        applied = requested;
    gPlayerEdits[index].value = applied;
    gPlayerEdits[index].available = true;

    char message[160];
    std::snprintf(message, sizeof(message), "%s updated to %.4f.",
                  kStats[index].label, applied);
    SetStatus(message);
}

void ScanPolice() {
    std::vector<Vehicle> found;
    for (const char *name : kCopVehicles) {
        Vehicle cop;
        if (LoadVehicle(name, cop))
            found.push_back(cop);
    }
    if (found.empty()) {
        gCops.clear();
        SetStatus("No known police collections were found. Try again after "
                  "the vault has loaded.", true);
        return;
    }

    gCops.swap(found);
    char message[128];
    std::snprintf(message, sizeof(message),
                  "Loaded %zu police vehicle collections.",
                  gCops.size());
    SetStatus(message);
}

void ApplyPoliceDelta(bool health, float delta) {
    if (!std::isfinite(delta)) {
        SetStatus("Enter a finite numeric delta.", true);
        return;
    }
    if (gCops.empty()) {
        SetStatus("Scan police collections first.", true);
        return;
    }

    std::vector<float *> pointers;
    std::unordered_set<float *> uniquePointers;
    for (Vehicle &cop : gCops) {
        float *value = static_cast<float *>(Attribute(
            health ? cop.damage : cop.pvehicle,
            health ? "HIT_POINTS" : "MASS"));
        if (!value)
            continue;
        if (!IsReadable(value, sizeof(float)) ||
            !IsWritable(value, sizeof(float)) ||
            !std::isfinite(*value)) {
            SetStatus("A police attribute could not be written safely.", true);
            return;
        }
        if (uniquePointers.insert(value).second)
            pointers.push_back(value);
    }
    if (pointers.empty()) {
        SetStatus("No editable police attributes were found.", true);
        return;
    }
    for (float *value : pointers) {
        const float changed = *value + delta;
        if (!std::isfinite(changed)) {
            SetStatus("The requested change is outside the finite range.", true);
            return;
        }
    }
    for (float *value : pointers)
        *value += delta;

    char message[160];
    std::snprintf(message, sizeof(message),
                  "Updated %s on %zu unique police collections.",
                  health ? "health" : "mass", pointers.size());
    SetStatus(message);
}

bool ApplyWorldSettings() {
    bool *disableTraffic =
        reinterpret_cast<bool *>(NFSMW_GLOBAL_SkipFEDisableTraffic);
    bool *disableCops =
        reinterpret_cast<bool *>(NFSMW_GLOBAL_SkipFEDisableCops);
    float *density =
        reinterpret_cast<float *>(NFSMW_GLOBAL_SkipFETrafficDensity);
    if (!IsWritable(disableTraffic, sizeof(bool)) ||
        !IsWritable(disableCops, sizeof(bool)) ||
        !IsWritable(density, sizeof(float)) ||
        !std::isfinite(gTrafficDensity)) {
        SetStatus("The world settings are not writable or density is invalid.",
                  true);
        return false;
    }

    *disableTraffic = gDisableTraffic;
    *disableCops = gDisableCops;
    *density = gTrafficDensity;
    SetStatus("AI traffic/cop globals updated. Spawned traffic is unchanged "
              "until the next event or reload.");
    return true;
}

void ReadWorldSettings() {
    const bool *disableTraffic =
        reinterpret_cast<const bool *>(NFSMW_GLOBAL_SkipFEDisableTraffic);
    const bool *disableCops =
        reinterpret_cast<const bool *>(NFSMW_GLOBAL_SkipFEDisableCops);
    const float *density =
        reinterpret_cast<const float *>(NFSMW_GLOBAL_SkipFETrafficDensity);
    if (!IsReadable(disableTraffic, sizeof(bool)) ||
        !IsReadable(disableCops, sizeof(bool)) ||
        !IsReadable(density, sizeof(float)) ||
        !std::isfinite(*density)) {
        SetStatus("The world settings could not be read safely.", true);
        return;
    }
    gDisableTraffic = *disableTraffic;
    gDisableCops = *disableCops;
    gTrafficDensity = *density;
    SetStatus("Current world settings loaded.");
}

void SetAIControl(bool forced) {
    using AIControlFn = void (NFSMW_CDECL *)(bool);
    const uintptr_t address = forced
        ? NFSMW_GEN_F_ForceAIControl
        : NFSMW_GEN_F_ClearAIControl;
    if (!IsReadable(reinterpret_cast<const void *>(address), 1)) {
        SetStatus("The AI control function is not available.", true);
        return;
    }
    reinterpret_cast<AIControlFn>(address)(forced);
    SetStatus(forced
                  ? "Forced AI control requested."
                  : "AI control released.");
}

bool IsMouseOrKeyboardMessage(UINT message) {
    return (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) ||
           (message >= WM_KEYFIRST && message <= WM_KEYLAST) ||
           message == WM_CHAR || message == WM_IME_CHAR;
}

LRESULT CALLBACK OverlayWndProc(HWND window, UINT message,
                                WPARAM wParam, LPARAM lParam) {
    if (!gShuttingDown &&
        ImGui_ImplWin32_WndProcHandler(window, message, wParam, lParam))
        return 1;
    if (!gShuttingDown && gVisible && IsMouseOrKeyboardMessage(message))
        return 1;
    return CallWindowProcA(gOriginalWndProc, window, message, wParam, lParam);
}

void ConfigureStyle() {
    ImGui::StyleColorsDark();
    ImGuiStyle &style = ImGui::GetStyle();
    style.WindowRounding = 6.0f;
    style.FrameRounding = 3.0f;
    style.GrabRounding = 3.0f;
    style.WindowBorderSize = 1.0f;
    style.FrameBorderSize = 0.0f;
    style.ItemSpacing = ImVec2(8.0f, 6.0f);

    ImVec4 *colors = style.Colors;
    colors[ImGuiCol_WindowBg] = ImVec4(0.055f, 0.060f, 0.070f, 0.98f);
    colors[ImGuiCol_Header] = ImVec4(0.72f, 0.30f, 0.07f, 0.70f);
    colors[ImGuiCol_HeaderHovered] = ImVec4(0.88f, 0.38f, 0.10f, 0.80f);
    colors[ImGuiCol_HeaderActive] = ImVec4(0.95f, 0.45f, 0.14f, 0.90f);
    colors[ImGuiCol_Tab] = ImVec4(0.16f, 0.17f, 0.19f, 1.0f);
    colors[ImGuiCol_TabHovered] = ImVec4(0.72f, 0.30f, 0.07f, 0.80f);
    colors[ImGuiCol_TabSelected] = ImVec4(0.24f, 0.24f, 0.27f, 1.0f);
    colors[ImGuiCol_Button] = ImVec4(0.18f, 0.20f, 0.23f, 1.0f);
    colors[ImGuiCol_ButtonHovered] = ImVec4(0.78f, 0.33f, 0.08f, 1.0f);
    colors[ImGuiCol_ButtonActive] = ImVec4(0.92f, 0.40f, 0.11f, 1.0f);
    colors[ImGuiCol_CheckMark] = ImVec4(1.0f, 0.48f, 0.16f, 1.0f);
    colors[ImGuiCol_FrameBg] = ImVec4(0.10f, 0.11f, 0.13f, 1.0f);
}

bool InitializeOverlay(IDirect3DDevice9 *device) {
    D3DDEVICE_CREATION_PARAMETERS creation{};
    if (FAILED(device->GetCreationParameters(&creation)) || !creation.hFocusWindow)
        return false;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    ConfigureStyle();

    if (!ImGui_ImplWin32_Init(creation.hFocusWindow) ||
        !ImGui_ImplDX9_Init(device)) {
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return false;
    }

    gDevice = device;
    gWindow = creation.hFocusWindow;
    gOriginalWndProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrA(gWindow, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(&OverlayWndProc)));
    if (!gOriginalWndProc) {
        ImGui_ImplDX9_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return false;
    }
    gWindowHooked = true;
    gImGuiInitialized = true;
    return true;
}

void PollHotkey() {
    const bool down = (GetAsyncKeyState(VK_F11) & 0x8000) != 0;
    if (down && !gF11Down) {
        gVisible = !gVisible;
        if (gVisible)
            SetStatus("Overlay open. Press F11 again to return to the game.");
    }
    gF11Down = down;
}

void DrawPlayerTab() {
    ImGui::TextUnformatted("Player vehicle");
    ImGui::Separator();
    ImGui::InputText("Vehicle collection", gVehicleName,
                     sizeof(gVehicleName));
    ImGui::SameLine();
    if (ImGui::Button("Scan"))
        ScanPlayer(gVehicleName);
    ImGui::SameLine();
    if (ImGui::Button("Detect"))
        ScanPlayer(nullptr);
    ImGui::TextWrapped(
        "The automatic name is available only with SkipFE. Normal play may "
        "require a known collection name such as bmwm3gtre46.");

    ImGui::Spacing();
    if (!gPlayer.pvehicle) {
        ImGui::TextDisabled("No vehicle loaded.");
        return;
    }

    ImGui::Text("Loaded: %s", gPlayer.name.c_str());
    if (ImGui::BeginTable("player_stats", 4,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                          ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Stat", ImGuiTableColumnFlags_WidthFixed, 180.0f);
        ImGui::TableSetupColumn("Value");
        ImGui::TableSetupColumn("Delta");
        ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthFixed,
                                150.0f);
        ImGui::TableHeadersRow();

        for (size_t index = 0; index < kStatCount; ++index) {
            StatEdit &edit = gPlayerEdits[index];
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(kStats[index].label);
            ImGui::TableSetColumnIndex(1);
            ImGui::BeginDisabled(!edit.available);
            ImGui::PushItemWidth(-1.0f);
            char valueId[32];
            std::snprintf(valueId, sizeof(valueId), "##value%zu", index);
            ImGui::InputFloat(valueId, &edit.value, 0.0f, 0.0f, "%.4f");
            ImGui::TableSetColumnIndex(2);
            char deltaId[32];
            std::snprintf(deltaId, sizeof(deltaId), "##delta%zu", index);
            ImGui::InputFloat(deltaId, &edit.delta, 0.0f, 0.0f, "%.4f");
            ImGui::PopItemWidth();
            ImGui::TableSetColumnIndex(3);
            char setId[40];
            std::snprintf(setId, sizeof(setId), "Set##set%zu", index);
            if (ImGui::Button(setId))
                ApplyPlayerStat(index, false);
            ImGui::SameLine();
            char addId[40];
            std::snprintf(addId, sizeof(addId), "Add##add%zu", index);
            if (ImGui::Button(addId))
                ApplyPlayerStat(index, true);
            ImGui::EndDisabled();
        }
        ImGui::EndTable();
    }
    ImGui::TextWrapped(
        "Acceleration scales the entire nine-point torque curve. Grip shifts "
        "both axles of static and dynamic grip by the same amount.");
}

void DrawPoliceTab() {
    ImGui::TextUnformatted("Police collections");
    ImGui::Separator();
    if (ImGui::Button("Scan police collections"))
        ScanPolice();
    ImGui::SameLine();
    ImGui::TextDisabled("%zu loaded", gCops.size());
    ImGui::InputFloat("Mass delta", &gCopMassDelta, 0.0f, 0.0f, "%.3f");
    ImGui::SameLine();
    if (ImGui::Button("Apply mass delta"))
        ApplyPoliceDelta(false, gCopMassDelta);
    ImGui::InputFloat("Health delta", &gCopHealthDelta, 0.0f, 0.0f, "%.3f");
    ImGui::SameLine();
    if (ImGui::Button("Apply health delta"))
        ApplyPoliceDelta(true, gCopHealthDelta);

    if (ImGui::BeginTable("cop_stats", 3,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders |
                          ImGuiTableFlags_ScrollY, ImVec2(0.0f, 280.0f))) {
        ImGui::TableSetupColumn("Collection");
        ImGui::TableSetupColumn("Mass");
        ImGui::TableSetupColumn("Health");
        ImGui::TableHeadersRow();
        for (Vehicle &cop : gCops) {
            float mass = 0.0f;
            float health = 0.0f;
            const bool hasMass = GetScalar(cop.pvehicle, "MASS", mass);
            const bool hasHealth =
                GetScalar(cop.damage, "HIT_POINTS", health);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(cop.name.c_str());
            ImGui::TableSetColumnIndex(1);
            hasMass ? ImGui::Text("%.3f", mass)
                    : ImGui::TextDisabled("n/a");
            ImGui::TableSetColumnIndex(2);
            hasHealth ? ImGui::Text("%.3f", health)
                      : ImGui::TextDisabled("n/a");
        }
        ImGui::EndTable();
    }
    ImGui::TextWrapped(
        "Shared attribute collections are updated only once. Effects apply "
        "when the relevant vehicle is spawned again.");
}

void DrawWorldTab() {
    ImGui::TextUnformatted("AI and traffic");
    ImGui::Separator();
    if (ImGui::Button("Read current globals"))
        ReadWorldSettings();
    ImGui::Checkbox("Disable newly spawned police", &gDisableCops);
    ImGui::Checkbox("Disable newly spawned traffic", &gDisableTraffic);
    ImGui::SliderFloat("SkipFE traffic density",
                       &gTrafficDensity, 0.0f, 2.0f, "%.2f");
    if (ImGui::Button("Apply world settings"))
        ApplyWorldSettings();

    ImGui::Spacing();
    ImGui::TextUnformatted("Player AI ownership");
    ImGui::Separator();
    if (ImGui::Button("Force AI control"))
        SetAIControl(true);
    ImGui::SameLine();
    if (ImGui::Button("Release AI control"))
        SetAIControl(false);
    ImGui::TextWrapped(
        "These controls call verified retail game functions. They affect the "
        "active player AI controller rather than editing a vehicle collection.");
}

void DrawAboutTab() {
    ImGui::TextUnformatted("NFSMW Stat Console 2.0");
    ImGui::Separator();
    ImGui::BulletText("F11: show or hide this overlay");
    ImGui::BulletText("Mouse, typing, and keyboard navigation are active while open");
    ImGui::BulletText("Changes target the retail NFSMW attribute vault");
    ImGui::BulletText("ImGui 1.91.6, MIT licensed and vendored in extern/imgui");
    ImGui::Spacing();
    ImGui::TextWrapped(
        "Attribute data is shared. A value changed here can affect other cars "
        "using the same engine, tires, transmission, or damage collection, "
        "and is not a permanent save-file edit.");
}

void DrawOverlay() {
    ImGuiViewport *viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x + 24.0f,
               viewport->WorkPos.y + 28.0f),
        ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(720.0f, 610.0f), ImGuiCond_FirstUseEver);

    if (ImGui::Begin("NFSMW Stat Console##main", &gVisible,
                     ImGuiWindowFlags_NoCollapse)) {
        ImGui::TextUnformatted("Performance, pursuit, and traffic controls");
        ImGui::SameLine();
        ImGui::TextDisabled("F11 hides");
        ImGui::Separator();

        if (ImGui::BeginTabBar("categories")) {
            if (ImGui::BeginTabItem("Player")) {
                DrawPlayerTab();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Police")) {
                DrawPoliceTab();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("AI & Traffic")) {
                DrawWorldTab();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("About")) {
                DrawAboutTab();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }

        ImGui::Separator();
        ImGui::TextColored(gStatus.error
                               ? ImVec4(1.0f, 0.40f, 0.25f, 1.0f)
                               : ImVec4(0.45f, 0.85f, 0.55f, 1.0f),
                           "%s", gStatus.text.c_str());
    }
    ImGui::End();
}

void OnEndScene(void *rawDevice) {
    if (gShuttingDown)
        return;
    IDirect3DDevice9 *device = static_cast<IDirect3DDevice9 *>(rawDevice);
    if (!device)
        return;
    if (!gImGuiInitialized && !InitializeOverlay(device))
        return;
    if (device != gDevice)
        return;

    PollHotkey();
    if (!gVisible)
        return;

    ImGui_ImplDX9_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    DrawOverlay();
    ImGui::EndFrame();
    ImGui::Render();
    ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
}

void OnReset(void *, int post) {
    if (!gImGuiInitialized)
        return;
    if (!post)
        ImGui_ImplDX9_InvalidateDeviceObjects();
    else
        ImGui_ImplDX9_CreateDeviceObjects();
}

void ShutdownOverlay() {
    if (InterlockedCompareExchange(&gShuttingDown, 1, 0))
        return;

    nfsmw_d3d9_uninstall();
    if (gWindowHooked && gWindow && gOriginalWndProc)
        SetWindowLongPtrA(gWindow, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(gOriginalWndProc));
    if (gImGuiInitialized) {
        ImGui_ImplDX9_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
    }
    gWindowHooked = false;
    gImGuiInitialized = false;
    gOriginalWndProc = nullptr;
    gWindow = nullptr;
    gDevice = nullptr;
}

} // namespace

NFSMW_PLUGIN_MAIN() {
    gF11Down = (GetAsyncKeyState(VK_F11) & 0x8000) != 0;
    gDisableTraffic =
        IsReadable(reinterpret_cast<void *>(NFSMW_GLOBAL_SkipFEDisableTraffic),
                   sizeof(bool)) &&
        *reinterpret_cast<bool *>(NFSMW_GLOBAL_SkipFEDisableTraffic);
    gDisableCops =
        IsReadable(reinterpret_cast<void *>(NFSMW_GLOBAL_SkipFEDisableCops),
                   sizeof(bool)) &&
        *reinterpret_cast<bool *>(NFSMW_GLOBAL_SkipFEDisableCops);
    const float *density =
        reinterpret_cast<const float *>(NFSMW_GLOBAL_SkipFETrafficDensity);
    if (IsReadable(density, sizeof(float)) && std::isfinite(*density))
        gTrafficDensity = *density;
    nfsmw_d3d9_install(&OnEndScene, &OnReset);
    return NFSMW_OK;
}

extern "C" NFSMW_EXPORT void NFSMWStatConsole_Unload() {
    ShutdownOverlay();
}

extern "C" NFSMW_EXPORT int BepInExNativePlugin_Unload() {
    ShutdownOverlay();
    return NFSMW_OK;
}
