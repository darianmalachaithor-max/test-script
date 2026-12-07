/*
 * NFSMW Stat Console — ImGui ASI overlay for Need for Speed: Most Wanted.
 *
 * Press F11 to show or hide the overlay. Attribute edits intentionally use
 * Collection::GetData and therefore affect vehicles spawned after a change.
 */

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d9.h>

#include <nfsmw_sdk/nfsmw_sdk.h>
#include <nfsmw_sdk/d3d9_hooks.h>

#include <imgui.h>
#include <backends/imgui_impl_dx9.h>
#include <backends/imgui_impl_win32.h>
#include "../extern/fonts/droid_sans_ttf.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <string>
#include <unordered_set>
#include <unordered_map>
#include <utility>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
    HWND window, UINT message, WPARAM wParam, LPARAM lParam);

NFSMW_PLUGIN_DECLARE("NFSMW Stat Console", "2.1.0", "darianmalachaithor-max")

namespace {

constexpr int kTorqueCurvePoints = 12;
constexpr float kEpsilon = 0.0001f;
constexpr float kMaxSaneFloat = 100000.0f;
constexpr float kMinTableRowHeight = 24.0f;
constexpr float kMaxTableRowHeight = 96.0f;

struct AxlePair {
    float front;
    float rear;
};

struct TripleVec {
    float x;
    float y;
    float z;
};

struct RefSpec {
    uint32_t classKey;
    uint32_t collKey;
    void *ptr;
};
static_assert(sizeof(RefSpec) == 12, "x86 RefSpec packing changed");

void RuntimeLog(const char *message);

struct Vehicle {
    std::string name;
    std::string vaultKey;
    nfsmw_Collection *pvehicle = nullptr;
    nfsmw_Collection *engine = nullptr;
    nfsmw_Collection *tires = nullptr;
    nfsmw_Collection *transmission = nullptr;
    nfsmw_Collection *damage = nullptr;
    nfsmw_Collection *chassis = nullptr;
    nfsmw_Collection *suspension = nullptr;
    nfsmw_Collection *induction = nullptr;
    std::vector<nfsmw_Collection *> suspensionCandidates;
};

struct PlayerVehicleEntry {
    const char *label;
    std::initializer_list<const char *> vaultKeys;
};

const PlayerVehicleEntry kPlayerVehicles[] = {
    {"BMW M3 GTR", {"bmwm3gtre46", "bmwm3gtr", "m3gtr"}},
    {"Lexus IS 300", {"is300", "lexusis300"}},
    {"Fiat Grande Punto", {"punto", "grandepunto", "fiatpunto"}},
    {"Chevrolet Cobalt SS", {"cobaltss", "cobalt"}},
    {"Volkswagen Golf GTI (Mk V)", {"golfgti", "golf5", "gti"}},
    {"Audi TT 3.2 Quattro", {"tt", "auditt"}},
    {"Audi A3 3.2 Quattro", {"a3", "audia3"}},
    {"Mitsubishi Eclipse GT", {"eclipsegt", "eclipse"}},
    {"Audi A4 3.2 FSI Quattro", {"a4", "audia4"}},
    {"Toyota Supra", {"supra", "supraturbo"}},
    {"Renault Clio V6", {"clio", "cliov6"}},
    {"Mazda RX-8", {"rx8", "mazdarx8"}},
    {"Vauxhall Monaro VXR", {"monaro", "monarovxr", "vauxhallmonaro"}},
    {"Cadillac CTS", {"cts", "cadillaccts"}},
    {"Ford Mustang GT", {"mustanggt", "mustang"}},
    {"Mitsubishi Lancer Evo VIII", {"evo8", "lancer8", "lancerevo8", "evo"}},
    {"Mercedes-Benz SL 500", {"sl500", "mercedessl500"}},
    {"Pontiac GTO", {"gto", "pontiacgto"}},
    {"Porsche Cayman S", {"caymans", "cayman", "porschecaymans"}},
    {"Subaru Impreza WRX STI", {"imprezawrx", "impreza", "wrxsti", "wrx"}},
    {"Mazda RX-7", {"rx7", "mazdarx7"}},
    {"Mercedes-Benz CLK 500", {"clk500", "clk", "mercedesclk500"}},
    {"Porsche Carrera GT", {"carreragt", "porschecarreragt"}},
    {"Mercedes-Benz SLR McLaren", {"slr", "slrmclaren", "mercedesslr"}},
    {"Ford GT", {"fordgt", "gt"}},
    {"Lamborghini Murcielago", {"murcielago", "lamborghinimurcielago"}},
    {"Chevrolet Corvette C6", {"corvette", "corvettec6", "c6"}},
    {"Porsche 911 Turbo S (996)", {"911turbo", "turbo996", "porsche911turbo"}},
    {"Lamborghini Gallardo", {"gallardo", "lamborghinigallardo"}},
    {"Dodge Viper SRT-10", {"viper", "vipersrt10", "dodgeviper"}},
    {"Porsche 911 Carrera S (997)", {"911s", "carrera997", "911carreras"}},
    {"Aston Martin DB9", {"db9", "astonmartindb9"}},
    {"Lotus Elise", {"elise", "lotuselise"}},
};

constexpr size_t kPlayerVehicleCount =
    sizeof(kPlayerVehicles) / sizeof(kPlayerVehicles[0]);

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
    loaded.vaultKey = name;
    loaded.pvehicle = Find("pvehicle", name.c_str());
    if (!loaded.pvehicle)
        return false;

    loaded.engine = Linked(loaded.pvehicle, "engine");
    loaded.tires = Linked(loaded.pvehicle, "tires");
    loaded.transmission = Linked(loaded.pvehicle, "transmission");
    loaded.damage = Linked(loaded.pvehicle, "damagespecs");
    loaded.chassis = Linked(loaded.pvehicle, "chassis");
    if (!loaded.chassis)
        loaded.chassis = Linked(loaded.pvehicle, "ecar");
    if (!loaded.chassis)
        loaded.chassis = Find("chassis", name.c_str());
    const auto addSuspension = [&](nfsmw_Collection *collection) {
        if (!collection)
            return;
        if (std::find(
                loaded.suspensionCandidates.begin(),
                loaded.suspensionCandidates.end(), collection) ==
            loaded.suspensionCandidates.end())
            loaded.suspensionCandidates.push_back(collection);
    };
    for (const char *attribute : {
             "suspension", "front_suspension", "rear_suspension",
             "suspensions"}) {
        addSuspension(Linked(loaded.pvehicle, attribute));
    }
    const RefSpec *suspensionRef =
        static_cast<const RefSpec *>(
            Attribute(loaded.pvehicle, "suspension"));
    if (IsReadable(suspensionRef, sizeof(RefSpec))) {
        char message[224] = {};
        std::snprintf(
            message, sizeof(message),
            "Suspension RefSpec vehicle=%s class=0x%08X "
            "collection=0x%08X ptr=0x%p",
            name.c_str(),
            suspensionRef->classKey, suspensionRef->collKey,
            suspensionRef->ptr);
        RuntimeLog(message);
    }
    for (const char *collectionName : {
             name.c_str(), "default", "player"}) {
        addSuspension(Find("suspension", collectionName));
    }
    loaded.suspension = loaded.suspensionCandidates.empty()
        ? nullptr : loaded.suspensionCandidates.front();
    loaded.induction = Linked(loaded.pvehicle, "induction");
    if (!loaded.induction && loaded.engine)
        loaded.induction = Linked(loaded.engine, "induction");
    if (!loaded.induction)
        loaded.induction = Find("induction", name.c_str());
    vehicle = loaded;
    return true;
}

bool LoadPlayerVehicle(size_t index, Vehicle &vehicle) {
    if (index >= kPlayerVehicleCount)
        return false;
    for (const char *key : kPlayerVehicles[index].vaultKeys) {
        if (!LoadVehicle(key, vehicle))
            continue;
        vehicle.name = kPlayerVehicles[index].label;
        return true;
    }
    return false;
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

bool IsSane(float value) {
    return std::isfinite(value) && std::fabs(value) <= kMaxSaneFloat;
}

bool GetNumeric(nfsmw_Collection *collection, const char *attribute,
                int index, float &out) {
    void *pointer = Attribute(collection, attribute, index);
    if (!IsReadable(pointer, sizeof(float)))
        return false;

    const float floating = *static_cast<const float *>(pointer);
    if (IsSane(floating)) {
        out = floating;
        return true;
    }
    const int32_t integer = *static_cast<const int32_t *>(pointer);
    if (IsSane(static_cast<float>(integer))) {
        out = static_cast<float>(integer);
        return true;
    }
    return false;
}

bool SetNumeric(nfsmw_Collection *collection, const char *attribute,
                int index, float value) {
    if (!std::isfinite(value))
        return false;
    void *pointer = Attribute(collection, attribute, index);
    if (!IsWritable(pointer, sizeof(float)))
        return false;

    const float currentFloat = *static_cast<const float *>(pointer);
    if (IsSane(currentFloat)) {
        *static_cast<float *>(pointer) = value;
        return true;
    }
    const long rounded = std::lround(value);
    if (rounded < INT32_MIN || rounded > INT32_MAX)
        return false;
    *static_cast<int32_t *>(pointer) = static_cast<int32_t>(rounded);
    return true;
}

bool GetPairAverage(nfsmw_Collection *collection, const char *attribute,
                    float &out) {
    const AxlePair *pair = static_cast<const AxlePair *>(
        Attribute(collection, attribute));
    if (!IsReadable(pair, sizeof(AxlePair)) ||
        !IsSane(pair->front) || !IsSane(pair->rear))
        return false;
    out = (pair->front + pair->rear) * 0.5f;
    return IsSane(out);
}

bool SetPairAverage(nfsmw_Collection *collection, const char *attribute,
                    float value) {
    if (!IsSane(value))
        return false;
    AxlePair *pair = static_cast<AxlePair *>(Attribute(collection, attribute));
    if (!IsWritable(pair, sizeof(AxlePair)) ||
        !IsSane(pair->front) || !IsSane(pair->rear))
        return false;
    const float delta = value - (pair->front + pair->rear) * 0.5f;
    const float front = pair->front + delta;
    const float rear = pair->rear + delta;
    if (!IsSane(front) || !IsSane(rear))
        return false;
    pair->front = front;
    pair->rear = rear;
    return true;
}

bool GetTripleX(nfsmw_Collection *collection, const char *attribute, float &out) {
    const TripleVec *value = static_cast<const TripleVec *>(
        Attribute(collection, attribute));
    if (!IsReadable(value, sizeof(TripleVec)) || !IsSane(value->x))
        return false;
    out = value->x;
    return true;
}

bool SetTripleX(nfsmw_Collection *collection, const char *attribute, float value) {
    if (!IsSane(value))
        return false;
    TripleVec *triple = static_cast<TripleVec *>(Attribute(collection, attribute));
    if (!IsWritable(triple, sizeof(TripleVec)) || !IsSane(triple->x))
        return false;
    triple->x = value;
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

enum StatCollection {
    kCollectionPlayer = 1 << 0,
    kCollectionEngine = 1 << 1,
    kCollectionTires = 1 << 2,
    kCollectionTransmission = 1 << 3,
    kCollectionChassis = 1 << 4,
    kCollectionSuspension = 1 << 5,
    kCollectionInduction = 1 << 6,
    kCollectionDamage = 1 << 7,
};

enum StatShape {
    kShapeNumeric,
    kShapePairAverage,
    kShapeTripleX,
    kShapeFlexible,
    kShapePeakTorque,
    kShapeBoolean,
};

struct TunableStat {
    const char *id;
    const char *label;
    const char *description;
    unsigned collections;
    std::initializer_list<const char *> attributes;
    int index = 0;
    StatShape shape = kShapeNumeric;
    float step = 0.1f;
};

const TunableStat kChassisStats[] = {
    {"aero_cg", "Aero CG", "Aerodynamic center of gravity", kCollectionChassis | kCollectionPlayer, {"AERO_CG", "AEROCG"}, 0, kShapeTripleX, 1.0f},
    {"aero_coeff", "Aero coefficient", "Overall aerodynamic downforce coefficient", kCollectionChassis | kCollectionPlayer, {"AERO_COEFFICIENT", "AEROCOEF", "DOWNFORCE"}, 0, kShapeNumeric, 0.05f},
    {"drag_coeff", "Drag coefficient", "High-speed aerodynamic drag", kCollectionChassis | kCollectionPlayer, {"DRAG_COEFFICIENT", "DRAGCOEF", "DRAG"}, 0, kShapeNumeric, 0.05f},
    {"front_axle", "Front axle", "Front axle position / geometry", kCollectionChassis | kCollectionPlayer, {"FRONT_AXLE", "FRONTAXLE"}, 0, kShapePairAverage, 1.0f},
    {"front_weight", "Front weight bias", "Front-to-rear weight distribution", kCollectionChassis | kCollectionPlayer, {"FRONT_WEIGHT_BIAS", "WEIGHT_BIAS", "FRONTWEIGHTBIAS"}, 0, kShapeNumeric, 1.0f},
    {"render_motion", "Render motion", "Visual chassis/body motion value", kCollectionChassis | kCollectionPlayer, {"RENDER_MOTION", "RENDERMOTION"}, 0, kShapeNumeric, 0.05f},
    {"track_width", "Track width", "Left-to-right wheel track width", kCollectionChassis | kCollectionPlayer, {"TRACK_WIDTH", "TRACKWIDTH"}, 0, kShapePairAverage, 1.0f},
    {"wheelbase", "Wheelbase", "Front-to-rear axle distance", kCollectionChassis | kCollectionPlayer, {"WHEEL_BASE", "WHEELBASE"}, 0, kShapeNumeric, 1.0f},
    {"mass", "Mass", "Vehicle body mass and impact inertia", kCollectionPlayer | kCollectionChassis, {"MASS", "mass"}, 0, kShapeNumeric, 5.0f},
};

const TunableStat kSuspensionStats[] = {
    {"ride_height", "Ride height", "Ground clearance and body ride height",
        kCollectionSuspension | kCollectionPlayer | kCollectionChassis,
        {"RIDE_HEIGHT", "RIDEHEIGHT", "ride_height",
         "RIDE_HEIGHT_FRONT", "RIDE_HEIGHT_REAR"},
        0, kShapeFlexible, 0.5f},
    {"spring_stiffness", "Spring stiffness", "Main coil spring rate",
        kCollectionSuspension | kCollectionChassis,
        {"SPRING_STIFFNESS", "SPRINGSTIFFNESS", "SPRING_RATE",
         "SPRING_STIFF", "SPRING"},
        0, kShapeFlexible, 25.0f},
    {"shock_stiffness", "Shock stiffness", "Shock absorber damping rate",
        kCollectionSuspension | kCollectionChassis,
        {"SHOCK_STIFFNESS", "SHOCKSTIFFNESS", "SHOCK_RATE",
         "SHOCK_STIFF", "SHOCK_DIGRESSION", "SHOCK"},
        0, kShapeFlexible, 2.0f},
};

const TunableStat kHandlingStats[] = {
    {"aspect_ratio", "Aspect ratio", "Tire sidewall-to-width ratio", kCollectionTires, {"ASPECT_RATIO", "ASPECTRATIO"}, 0, kShapePairAverage, 1.0f},
    {"dynamic_grip", "Dynamic grip", "Grip while sliding", kCollectionTires, {"DYNAMIC_GRIP", "DYNAMICGRIP"}, 0, kShapePairAverage, 0.25f},
    {"grip_scale", "Grip scale", "Global tire grip multiplier", kCollectionTires, {"GRIP_SCALE", "GRIPSCALE"}, 0, kShapeNumeric, 0.05f},
    {"rim_size", "Rim size", "Wheel rim diameter", kCollectionTires, {"RIM_SIZE", "RIMSIZE"}, 0, kShapePairAverage, 1.0f},
    {"section_width", "Section width", "Tire tread section width", kCollectionTires, {"SECTION_WIDTH", "SECTIONWIDTH"}, 0, kShapePairAverage, 1.0f},
    {"static_grip", "Static grip", "Grip before traction breaks", kCollectionTires, {"STATIC_GRIP", "STATICGRIP"}, 0, kShapePairAverage, 0.25f},
    {"steering", "Steering", "Steering lock and turn-in sensitivity", kCollectionTires, {"STEERING", "steering"}, 0, kShapeNumeric, 0.05f},
    {"yaw_control", "Yaw control", "Yaw stability and rotation control", kCollectionTires, {"YAW_CONTROL", "YAWCONTROL"}, 0, kShapeNumeric, 0.05f},
    {"yaw_speed", "Yaw speed", "Rate of yaw rotation", kCollectionTires, {"YAW_SPEED", "YAWSPEED"}, 0, kShapeNumeric, 0.05f},
};

const TunableStat kEngineStats[] = {
    {"engine_braking", "Engine braking", "Deceleration while off throttle", kCollectionEngine, {"ENGINE_BRAKING"}, 0, kShapeNumeric, 0.05f},
    {"flywheel_mass", "Flywheel mass", "Engine RPM spin-up and decay", kCollectionEngine, {"FLYWHEEL_MASS"}, 0, kShapeNumeric, 1.0f},
    {"idle", "Idle", "Idle engine RPM", kCollectionEngine, {"IDLE"}, 0, kShapeNumeric, 50.0f},
    {"max_rpm", "Max RPM", "Maximum engine RPM", kCollectionEngine, {"MAX_RPM"}, 0, kShapeNumeric, 250.0f},
    {"redline", "Redline", "Shift redline RPM", kCollectionEngine, {"RED_LINE"}, 0, kShapeNumeric, 250.0f},
    {"speed_limiter", "Speed limiter", "Top-speed limiter threshold", kCollectionEngine, {"SPEED_LIMITER"}, 0, kShapeNumeric, 0.05f},
    {"peak_torque", "Peak torque / acceleration", "Scales the complete torque curve", kCollectionEngine, {"TORQUE"}, 0, kShapePeakTorque, 5.0f},
};

const TunableStat kTransmissionStats[] = {
    {"clutch_slip", "Clutch slip", "Clutch slip ratio under power", kCollectionTransmission, {"CLUTCH_SLIP"}, 0, kShapeNumeric, 0.1f},
    {"differential", "Differential", "Differential lock and torque transfer", kCollectionTransmission, {"DIFFERENTIAL"}, 0, kShapeNumeric, 0.1f},
    {"final_gear", "Final gear", "Final drive ratio", kCollectionTransmission, {"FINAL_GEAR"}, 0, kShapeNumeric, 0.1f},
    {"gear_eff_0", "Gear efficiency 0", "Efficiency multiplier index 0", kCollectionTransmission, {"GEAR_EFFICIENCY"}, 0, kShapeNumeric, 0.1f},
    {"gear_eff_1", "Gear efficiency 1", "Efficiency multiplier index 1", kCollectionTransmission, {"GEAR_EFFICIENCY"}, 1, kShapeNumeric, 0.1f},
    {"gear_eff_2", "Gear efficiency 2", "Efficiency multiplier index 2", kCollectionTransmission, {"GEAR_EFFICIENCY"}, 2, kShapeNumeric, 0.1f},
    {"gear_ratio_0", "Gear ratio 0", "Gear ratio index 0", kCollectionTransmission, {"GEAR_RATIO"}, 0, kShapeNumeric, 0.1f},
    {"gear_ratio_1", "Gear ratio 1", "Gear ratio index 1", kCollectionTransmission, {"GEAR_RATIO"}, 1, kShapeNumeric, 0.1f},
    {"gear_ratio_2", "Gear ratio 2", "Gear ratio index 2", kCollectionTransmission, {"GEAR_RATIO"}, 2, kShapeNumeric, 0.1f},
    {"gear_ratio_3", "Gear ratio 3", "Gear ratio index 3", kCollectionTransmission, {"GEAR_RATIO"}, 3, kShapeNumeric, 0.1f},
    {"gear_ratio_4", "Gear ratio 4", "Gear ratio index 4", kCollectionTransmission, {"GEAR_RATIO"}, 4, kShapeNumeric, 0.1f},
    {"gear_ratio_5", "Gear ratio 5", "Gear ratio index 5", kCollectionTransmission, {"GEAR_RATIO"}, 5, kShapeNumeric, 0.1f},
    {"gear_ratio_6", "Gear ratio 6", "Gear ratio index 6", kCollectionTransmission, {"GEAR_RATIO"}, 6, kShapeNumeric, 0.1f},
    {"optimal_shift", "Optimal shift", "Target shift RPM / timing", kCollectionTransmission, {"OPTIMAL_SHIFT"}, 0, kShapeNumeric, 50.0f},
    {"shift_speed", "Shift speed", "Gear shift duration and speed", kCollectionTransmission, {"SHIFT_SPEED"}, 0, kShapeNumeric, 0.02f},
    {"torque_converter", "Torque converter", "Automatic converter coupling", kCollectionTransmission, {"TORQUE_CONVERTER"}, 0, kShapeNumeric, 0.1f},
    {"torque_split", "Torque split", "Front/rear torque split", kCollectionTransmission, {"TORQUE_SPLIT"}, 0, kShapeNumeric, 0.1f},
};

const TunableStat kTurboStats[] = {
    {"high_boost", "High boost", "High boost pressure multiplier", kCollectionInduction, {"HIGH_BOOST"}, 0, kShapeNumeric, 0.05f},
    {"low_boost", "Low boost", "Low boost pressure multiplier", kCollectionInduction, {"LOW_BOOST"}, 0, kShapeNumeric, 0.05f},
    {"psi", "PSI", "Peak boost pressure", kCollectionInduction, {"PSI"}, 0, kShapeNumeric, 0.5f},
    {"spool", "Spool", "Turbine spool response / lag", kCollectionInduction, {"SPOOL"}, 0, kShapeNumeric, 0.05f},
    {"spool_down", "Spool down time", "Boost decay time after throttle release", kCollectionInduction, {"SPOOL_TIME_DOWN"}, 0, kShapeNumeric, 0.05f},
    {"spool_up", "Spool up time", "Boost build time", kCollectionInduction, {"SPOOL_TIME_UP"}, 0, kShapeNumeric, 0.05f},
    {"vacuum", "Vacuum", "Intake vacuum at closed throttle", kCollectionInduction, {"VACUUM"}, 0, kShapeNumeric, 0.05f},
};

const TunableStat kCopVehicleStats[] = {
    {"cop_mass", "Mass", "Police vehicle mass", kCollectionPlayer, {"MASS"}, 0, kShapeNumeric, 5.0f},
    {"cop_health", "Health", "Police damage-spec hit points", kCollectionDamage, {"HIT_POINTS"}, 0, kShapeNumeric, 0.05f},
    {"cop_peak_torque", "Peak torque / acceleration", "Scales the cop torque curve", kCollectionEngine, {"TORQUE"}, 0, kShapePeakTorque, 5.0f},
    {"cop_static_grip", "Static grip", "Average static grip", kCollectionTires, {"STATIC_GRIP"}, 0, kShapePairAverage, 0.25f},
    {"cop_dynamic_grip", "Dynamic grip", "Average moving/sliding grip", kCollectionTires, {"DYNAMIC_GRIP"}, 0, kShapePairAverage, 0.25f},
    {"cop_steering", "Steering", "Steering lock / turn response", kCollectionTires, {"STEERING"}, 0, kShapeNumeric, 0.05f},
    {"cop_engine_braking", "Engine braking", "Deceleration off throttle", kCollectionEngine, {"ENGINE_BRAKING"}, 0, kShapeNumeric, 0.05f},
    {"cop_flywheel_mass", "Flywheel mass", "Engine response inertia", kCollectionEngine, {"FLYWHEEL_MASS"}, 0, kShapeNumeric, 1.0f},
    {"cop_idle", "Idle RPM", "Idle engine RPM", kCollectionEngine, {"IDLE"}, 0, kShapeNumeric, 50.0f},
    {"cop_max_rpm", "Max RPM", "Maximum engine RPM", kCollectionEngine, {"MAX_RPM"}, 0, kShapeNumeric, 250.0f},
    {"cop_redline", "Redline RPM", "Shift redline RPM", kCollectionEngine, {"RED_LINE"}, 0, kShapeNumeric, 250.0f},
    {"cop_speed_limiter", "Top speed limiter", "Engine speed limiter threshold", kCollectionEngine, {"SPEED_LIMITER"}, 0, kShapeNumeric, 1.0f},
    {"cop_final_gear", "Final gear", "Final drive ratio", kCollectionTransmission, {"FINAL_GEAR"}, 0, kShapeNumeric, 0.1f},
    {"cop_gear_eff_0", "Gear efficiency 0", "Efficiency slot 0", kCollectionTransmission, {"GEAR_EFFICIENCY"}, 0, kShapeNumeric, 0.1f},
    {"cop_gear_eff_1", "Gear efficiency 1", "Efficiency slot 1", kCollectionTransmission, {"GEAR_EFFICIENCY"}, 1, kShapeNumeric, 0.1f},
    {"cop_gear_eff_2", "Gear efficiency 2", "Efficiency slot 2", kCollectionTransmission, {"GEAR_EFFICIENCY"}, 2, kShapeNumeric, 0.1f},
    {"cop_gear_0", "Gear ratio 0", "Gear ratio slot 0", kCollectionTransmission, {"GEAR_RATIO"}, 0, kShapeNumeric, 0.1f},
    {"cop_gear_1", "Gear ratio 1", "Gear ratio slot 1", kCollectionTransmission, {"GEAR_RATIO"}, 1, kShapeNumeric, 0.1f},
    {"cop_gear_2", "Gear ratio 2", "Gear ratio slot 2", kCollectionTransmission, {"GEAR_RATIO"}, 2, kShapeNumeric, 0.1f},
    {"cop_gear_3", "Gear ratio 3", "Gear ratio slot 3", kCollectionTransmission, {"GEAR_RATIO"}, 3, kShapeNumeric, 0.1f},
    {"cop_gear_4", "Gear ratio 4", "Gear ratio slot 4", kCollectionTransmission, {"GEAR_RATIO"}, 4, kShapeNumeric, 0.1f},
    {"cop_gear_5", "Gear ratio 5", "Gear ratio slot 5", kCollectionTransmission, {"GEAR_RATIO"}, 5, kShapeNumeric, 0.1f},
    {"cop_gear_6", "Gear ratio 6", "Gear ratio slot 6", kCollectionTransmission, {"GEAR_RATIO"}, 6, kShapeNumeric, 0.1f},
    {"cop_high_boost", "High boost", "Induction high boost", kCollectionInduction, {"HIGH_BOOST"}, 0, kShapeNumeric, 0.05f},
    {"cop_low_boost", "Low boost", "Induction low boost", kCollectionInduction, {"LOW_BOOST"}, 0, kShapeNumeric, 0.05f},
    {"cop_psi", "Boost PSI", "Induction peak pressure", kCollectionInduction, {"PSI"}, 0, kShapeNumeric, 0.5f},
    {"cop_spool", "Spool", "Turbine spool response", kCollectionInduction, {"SPOOL"}, 0, kShapeNumeric, 0.05f},
    {"cop_spool_down", "Spool down time", "Boost decay time", kCollectionInduction, {"SPOOL_TIME_DOWN"}, 0, kShapeNumeric, 0.05f},
    {"cop_spool_up", "Spool up time", "Boost build time", kCollectionInduction, {"SPOOL_TIME_UP"}, 0, kShapeNumeric, 0.05f},
    {"cop_vacuum", "Vacuum", "Intake vacuum", kCollectionInduction, {"VACUUM"}, 0, kShapeNumeric, 0.05f},
};

constexpr size_t kChassisStatCount =
    sizeof(kChassisStats) / sizeof(kChassisStats[0]);
constexpr size_t kSuspensionStatCount =
    sizeof(kSuspensionStats) / sizeof(kSuspensionStats[0]);
constexpr size_t kHandlingStatCount =
    sizeof(kHandlingStats) / sizeof(kHandlingStats[0]);
constexpr size_t kEngineStatCount =
    sizeof(kEngineStats) / sizeof(kEngineStats[0]);
constexpr size_t kTransmissionStatCount =
    sizeof(kTransmissionStats) / sizeof(kTransmissionStats[0]);
constexpr size_t kTurboStatCount =
    sizeof(kTurboStats) / sizeof(kTurboStats[0]);
constexpr size_t kCopVehicleStatCount =
    sizeof(kCopVehicleStats) / sizeof(kCopVehicleStats[0]);

const char *const kCopVehicles[] = {
    "copmidsize", "copsport", "copsporthench", "copsuv", "copsuvl",
    "copsuvpatrol", "copcross", "copgto", "copghost", "copsportghost",
    "copgtoghost", "cop1", "copheli",
};

struct StatEdit {
    float value = 0.0f;
    float original = 0.0f;
    float delta = 0.0f;
    bool available = false;
    bool hasOriginal = false;
    std::string diagnostic;
};

std::vector<nfsmw_Collection *> StatCollections(Vehicle &vehicle,
                                                unsigned mask) {
    std::vector<nfsmw_Collection *> collections;
    collections.reserve(8);
    const auto append = [&](unsigned flag, nfsmw_Collection *collection) {
        if (!(mask & flag) || !collection)
            return;
        if (std::find(collections.begin(), collections.end(), collection) ==
            collections.end())
            collections.push_back(collection);
    };
    append(kCollectionPlayer, vehicle.pvehicle);
    append(kCollectionEngine, vehicle.engine);
    append(kCollectionTires, vehicle.tires);
    append(kCollectionTransmission, vehicle.transmission);
    append(kCollectionChassis, vehicle.chassis);
    if (mask & kCollectionSuspension) {
        for (nfsmw_Collection *collection : vehicle.suspensionCandidates)
            append(kCollectionSuspension, collection);
        append(kCollectionSuspension, vehicle.suspension);
    }
    append(kCollectionInduction, vehicle.induction);
    append(kCollectionDamage, vehicle.damage);
    return collections;
}

bool GetTunableStat(Vehicle &vehicle, const TunableStat &stat, float &out) {
    if (stat.shape == kShapePeakTorque)
        return GetAcceleration(vehicle, out);

    for (const char *attribute : stat.attributes) {
        for (nfsmw_Collection *collection :
             StatCollections(vehicle, stat.collections)) {
            bool found = false;
            switch (stat.shape) {
            case kShapePairAverage:
                found = GetPairAverage(collection, attribute, out);
                break;
            case kShapeTripleX:
                found = GetTripleX(collection, attribute, out);
                break;
            case kShapeFlexible:
                found = GetPairAverage(collection, attribute, out) ||
                    GetNumeric(collection, attribute, stat.index, out) ||
                    GetTripleX(collection, attribute, out);
                break;
            case kShapeNumeric:
            case kShapeBoolean:
                found = GetNumeric(collection, attribute, stat.index, out);
                break;
            case kShapePeakTorque:
                break;
            }
            if (found)
                return true;
        }
    }
    return false;
}

bool SetTunableStat(Vehicle &vehicle, const TunableStat &stat, float value) {
    if (!IsSane(value))
        return false;
    if (stat.shape == kShapePeakTorque)
        return SetAcceleration(vehicle, value);

    for (const char *attribute : stat.attributes) {
        for (nfsmw_Collection *collection :
             StatCollections(vehicle, stat.collections)) {
            bool written = false;
            switch (stat.shape) {
            case kShapePairAverage:
                written = SetPairAverage(collection, attribute, value);
                break;
            case kShapeTripleX:
                written = SetTripleX(collection, attribute, value);
                break;
            case kShapeFlexible:
                {
                    float pairValue = 0.0f;
                    if (GetPairAverage(collection, attribute, pairValue))
                        written = SetPairAverage(collection, attribute, value);
                    else
                        written = SetNumeric(
                            collection, attribute, stat.index, value) ||
                            SetTripleX(collection, attribute, value);
                }
                break;
            case kShapeNumeric:
                written = SetNumeric(collection, attribute, stat.index, value);
                break;
            case kShapeBoolean:
                written = SetNumeric(collection, attribute, stat.index,
                                     value >= 0.5f ? 1.0f : 0.0f);
                break;
            case kShapePeakTorque:
                break;
            }
            if (written)
                return true;
        }
    }
    return false;
}

bool CanWriteTunableStat(Vehicle &vehicle, const TunableStat &stat) {
    float current = 0.0f;
    if (!GetTunableStat(vehicle, stat, current))
        return false;
    for (nfsmw_Collection *collection :
         StatCollections(vehicle, stat.collections)) {
        for (const char *attribute : stat.attributes) {
            void *pointer = Attribute(collection, attribute, stat.index);
            if (stat.shape == kShapePairAverage ||
                stat.shape == kShapeFlexible)
                pointer = Attribute(collection, attribute, 0);
            const size_t bytes =
                stat.shape == kShapeTripleX ? sizeof(TripleVec) :
                (stat.shape == kShapePairAverage ||
                 stat.shape == kShapeFlexible) ? sizeof(AxlePair) :
                sizeof(float);
            if (IsWritable(pointer, bytes))
                return true;
        }
    }
    return stat.shape == kShapePeakTorque &&
        GetAcceleration(vehicle, current);
}

std::array<StatEdit, kChassisStatCount> gChassisEdits;
std::array<StatEdit, kSuspensionStatCount> gSuspensionEdits;
std::array<StatEdit, kHandlingStatCount> gHandlingEdits;
std::array<StatEdit, kEngineStatCount> gEngineEdits;
std::array<StatEdit, kTransmissionStatCount> gTransmissionEdits;
std::array<StatEdit, kTurboStatCount> gTurboEdits;
std::array<StatEdit, kCopVehicleStatCount> gCopVehicleEdits;

struct StatusMessage {
    std::string text = "Press F11 to toggle the overlay.";
    bool error = false;
};

enum AppearanceColor {
    kAppearanceText = 0,
    kAppearanceWindowBg,
    kAppearanceChildBg,
    kAppearanceFrameBg,
    kAppearanceBorder,
    kAppearanceAccent,
    kAppearanceButton,
    kAppearanceCheck,
    kAppearanceColorCount,
};

struct AppearanceSettings {
    float fontScale = 1.0f;
    std::array<ImVec4, kAppearanceColorCount> colors = {{
        ImVec4(0.92f, 0.94f, 0.96f, 1.0f),
        ImVec4(0.055f, 0.060f, 0.070f, 0.98f),
        ImVec4(0.08f, 0.09f, 0.10f, 0.96f),
        ImVec4(0.10f, 0.11f, 0.13f, 1.0f),
        ImVec4(0.30f, 0.32f, 0.35f, 0.85f),
        ImVec4(0.72f, 0.30f, 0.07f, 1.0f),
        ImVec4(0.18f, 0.20f, 0.23f, 1.0f),
        ImVec4(1.0f, 0.48f, 0.16f, 1.0f),
    }};
};

Vehicle gPlayer;
std::vector<Vehicle> gCops;
int gSelectedCopVehicle = -1;
StatEdit gPlayerEdits[kStatCount];
StatEdit gBrakeEdit;
int gSelectedPlayerVehicle = -1;
bool gTriedAutoPlayerVehicle = false;
StatusMessage gStatus;
float gTrafficDensity = 1.0f;
bool gDisableTraffic = false;
bool gDisableCops = false;

volatile LONG gVisible = 0;
volatile LONG gF11Down = 0;
bool gImGuiInitialized = false;
bool gWindowHooked = false;
volatile LONG gShuttingDown = 0;
HWND gWindow = nullptr;
WNDPROC gOriginalWndProc = nullptr;
DWORD gKeyboardThread = 0;
volatile LONG gWndProcSawF11 = 0;
DWORD gLastF11ToggleTick = 0;
volatile LONG gDetailedFrameLogs = 0;
IDirect3DDevice9 *gDevice = nullptr;
ImVec2 gMainWindowPosition(24.0f, 28.0f);
ImVec2 gMainWindowSize(820.0f, 660.0f);
bool gHaveMainWindowGeometry = false;
std::string gImGuiIniPath;
std::string gAppearanceIniPath;
AppearanceSettings gAppearanceDefaults;
AppearanceSettings gAppearance;
AppearanceSettings gPendingAppearance;
bool gAppearanceLoaded = false;
float gPaintBodyColor[3] = {0.72f, 0.05f, 0.03f};
float gPaintTintColor[4] = {0.08f, 0.10f, 0.13f, 0.65f};
int gWindowTintPreset = 0;
std::map<std::string, float> gTableRowHeights;
IDirect3DDevice9 *gInitFailedDevice = nullptr;
bool gInitFailureLogged = false;
bool gRenderCallbackLogged = false;
bool gDuplicateCallbackLogged = false;
bool gDuplicateInitLogged = false;
bool gLoadingIndicatorLogged = false;
bool gFirstOverlayFrameLogged = false;
bool gUsingDefaultFontFallback = false;
bool gFontTextureReady = false;
volatile LONG gRenderFromPresent = 0;
volatile LONG gRenderFrameCount = 0;
volatile LONG gFrameActive = 0;

std::string PluginDirectoryPath() {
    char modulePath[MAX_PATH] = {};
    HMODULE module = nullptr;
    if (!GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(&PluginDirectoryPath), &module) ||
        !module)
        return {};
    const DWORD length =
        GetModuleFileNameA(module, modulePath, sizeof(modulePath));
    if (!length || length >= sizeof(modulePath))
        return {};
    std::string path(modulePath, length);
    const size_t slash = path.find_last_of("\\/");
    if (slash == std::string::npos)
        return {};
    return path.substr(0, slash + 1);
}

void EnsureConfigPaths() {
    if (!gImGuiIniPath.empty())
        return;
    const std::string directory = PluginDirectoryPath();
    gImGuiIniPath =
        directory.empty() ? "NFSMWStatConsole.imgui.ini"
                          : directory + "NFSMWStatConsole.imgui.ini";
    gAppearanceIniPath =
        directory.empty() ? "NFSMWStatConsole.appearance.ini"
                          : directory + "NFSMWStatConsole.appearance.ini";
}

void SetStatus(const char *message, bool error = false);

const char *const kResizableTableIds[] = {
    "quick_player_stats", "chassis_stats", "suspension_stats",
    "handling_stats", "engine_stats", "transmission_stats", "turbo_stats",
    "police_stats", "cop_vehicle_stats", "cop_stats", "ai_racer_stats",
    "traffic_stats", "appearance_colors"
};

float TableRowHeight(const char *tableId) {
    const auto found = gTableRowHeights.find(tableId);
    return found == gTableRowHeights.end() ? 34.0f : found->second;
}

void LoadLayoutSettings() {
    EnsureConfigPaths();
    if (!gTableRowHeights.empty())
        return;
    for (const char *tableId : kResizableTableIds) {
        char key[96] = {};
        std::snprintf(key, sizeof(key), "RowHeight.%s", tableId);
        char text[32] = {};
        float height = 34.0f;
        if (GetPrivateProfileStringA(
                "Layout", key, "", text, sizeof(text),
                gAppearanceIniPath.c_str()) && *text) {
            char *end = nullptr;
            const float parsed = std::strtof(text, &end);
            if (end != text && std::isfinite(parsed))
                height = parsed;
        }
        gTableRowHeights[tableId] =
            std::clamp(height, kMinTableRowHeight, kMaxTableRowHeight);
    }
}

void SaveLayoutSettings() {
    EnsureConfigPaths();
    for (const auto &entry : gTableRowHeights) {
        char key[96] = {};
        char value[32] = {};
        std::snprintf(key, sizeof(key), "RowHeight.%s", entry.first.c_str());
        std::snprintf(value, sizeof(value), "%.3f", entry.second);
        WritePrivateProfileStringA(
            "Layout", key, value, gAppearanceIniPath.c_str());
    }
}

void DrawRowResizeHandle(const char *tableId) {
    float &height = gTableRowHeights[tableId];
    ImGui::PushID(tableId);
    ImGui::PushID("row_height_resize");
    ImGui::InvisibleButton("##row-height", ImVec2(-1.0f, 8.0f));
    const bool hovered = ImGui::IsItemHovered();
    const bool dragging = ImGui::IsItemActive() &&
        ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f);
    if (hovered || dragging)
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if (dragging) {
        height = std::clamp(
            height + ImGui::GetIO().MouseDelta.y,
            kMinTableRowHeight, kMaxTableRowHeight);
    }
    const ImVec2 start = ImGui::GetItemRectMin();
    const ImVec2 end = ImGui::GetItemRectMax();
    ImGui::GetWindowDrawList()->AddLine(
        ImVec2(start.x, (start.y + end.y) * 0.5f),
        ImVec2(end.x, (start.y + end.y) * 0.5f),
        ImGui::GetColorU32(hovered || dragging
                           ? ImGuiCol_ResizeGripActive
                           : ImGuiCol_ResizeGrip),
        1.0f);
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        SaveLayoutSettings();
        SetStatus("Table row height saved beside the ASI.");
    }
    ImGui::PopID();
    ImGui::PopID();
}

std::string RuntimeLogPath() {
    EnsureConfigPaths();
    const std::string directory = PluginDirectoryPath();
    return directory.empty()
        ? "NFSMWStatConsole.log"
        : directory + "NFSMWStatConsole.log";
}

void RuntimeLog(const char *message) {
    const std::string path = RuntimeLogPath();
    HANDLE file = CreateFileA(
        path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;

    char line[640] = {};
    const int length = std::snprintf(
        line, sizeof(line), "[%lu] %s\r\n", GetTickCount(), message);
    if (length > 0) {
        DWORD written = 0;
        WriteFile(file, line,
                  static_cast<DWORD>(
                      std::min<size_t>(static_cast<size_t>(length),
                                       sizeof(line) - 1)),
                  &written, nullptr);
    }
    CloseHandle(file);
}

void OnD3DStatus(const char *message, void *device) {
    if (std::strstr(message, "EndScene selected"))
        InterlockedExchange(&gRenderFromPresent, 0);
    else if (std::strstr(message, "Present selected"))
        InterlockedExchange(&gRenderFromPresent, 1);

    if (device) {
        char line[192] = {};
        std::snprintf(line, sizeof(line), "%s device=0x%p",
                      message, device);
        RuntimeLog(line);
    } else {
        RuntimeLog(message);
    }
}

void SetStatus(const char *message, bool error) {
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

size_t RefreshTunableEdits(Vehicle &vehicle,
                           const TunableStat *stats, size_t count,
                           StatEdit *edits, bool captureOriginal) {
    size_t available = 0;
    for (size_t index = 0; index < count; ++index) {
        StatEdit &edit = edits[index];
        edit.available =
            GetTunableStat(vehicle, stats[index], edit.value);
        edit.available =
            edit.available &&
            CanWriteTunableStat(vehicle, stats[index]);
        if (!edit.available)
            edit.diagnostic =
                "No linked collection exposes both a readable value "
                "and safe writable target.";
        else
            edit.diagnostic.clear();
        if (edit.available) {
            if (captureOriginal || !edit.hasOriginal)
                edit.original = edit.value;
            edit.hasOriginal = true;
            ++available;
        }
        edit.delta = 0.0f;
    }
    return available;
}

void RefreshAllPlayerEdits(bool captureOriginal) {
    RefreshTunableEdits(gPlayer, kChassisStats, kChassisStatCount,
                        gChassisEdits.data(), captureOriginal);
    RefreshTunableEdits(gPlayer, kSuspensionStats, kSuspensionStatCount,
                        gSuspensionEdits.data(), captureOriginal);
    RefreshTunableEdits(gPlayer, kHandlingStats, kHandlingStatCount,
                        gHandlingEdits.data(), captureOriginal);
    RefreshTunableEdits(gPlayer, kEngineStats, kEngineStatCount,
                        gEngineEdits.data(), captureOriginal);
    RefreshTunableEdits(gPlayer, kTransmissionStats, kTransmissionStatCount,
                        gTransmissionEdits.data(), captureOriginal);
    RefreshTunableEdits(gPlayer, kTurboStats, kTurboStatCount,
                        gTurboEdits.data(), captureOriginal);
}

bool GetBrakes(Vehicle &vehicle, float &out) {
    const char *const attributes[] = {
        "BRAKES", "brakes", "BRAKE_STRENGTH", "MAX_BRAKE", "BRAKE"
    };
    nfsmw_Collection *collections[] = {
        vehicle.tires, vehicle.pvehicle, vehicle.engine,
        vehicle.transmission, vehicle.induction
    };
    for (const char *attribute : attributes) {
        for (nfsmw_Collection *collection : collections) {
            float value = 0.0f;
            if (GetNumeric(collection, attribute, 0, value) &&
                value >= 0.0f && value <= 500.0f) {
                out = value;
                return true;
            }
        }
    }
    return false;
}

bool SetBrakes(Vehicle &vehicle, float value) {
    if (!IsSane(value) || value < 0.0f)
        return false;
    const char *const attributes[] = {
        "BRAKES", "brakes", "BRAKE_STRENGTH", "MAX_BRAKE", "BRAKE"
    };
    nfsmw_Collection *collections[] = {
        vehicle.tires, vehicle.pvehicle, vehicle.engine,
        vehicle.transmission, vehicle.induction
    };
    for (const char *attribute : attributes) {
        for (nfsmw_Collection *collection : collections) {
            float current = 0.0f;
            if (GetNumeric(collection, attribute, 0, current) &&
                current >= 0.0f && current <= 500.0f)
                return SetNumeric(collection, attribute, 0, value);
        }
    }
    return false;
}

bool FinishPlayerScan(Vehicle candidate) {
    gPlayer = std::move(candidate);
    const std::string name = gPlayer.name;
    int available = 0;
    for (size_t index = 0; index < kStatCount; ++index) {
        gPlayerEdits[index].available =
            kStats[index].get(gPlayer, gPlayerEdits[index].value);
        if (gPlayerEdits[index].available) {
            gPlayerEdits[index].original = gPlayerEdits[index].value;
            gPlayerEdits[index].hasOriginal = true;
        }
        gPlayerEdits[index].delta = 0.0f;
        available += gPlayerEdits[index].available ? 1 : 0;
    }
    RefreshAllPlayerEdits(true);
    gBrakeEdit.available = GetBrakes(gPlayer, gBrakeEdit.value);
    if (gBrakeEdit.available) {
        gBrakeEdit.original = gBrakeEdit.value;
        gBrakeEdit.hasOriginal = true;
    }
    gBrakeEdit.delta = 0.0f;
    constexpr size_t total = kChassisStatCount + kSuspensionStatCount +
        kHandlingStatCount + kEngineStatCount + kTransmissionStatCount +
        kTurboStatCount;

    char message[192];
    std::snprintf(message, sizeof(message),
                  "Loaded %s. %d quick controls and %d categorized stats indexed.",
                  name.c_str(), available, static_cast<int>(total));
    SetStatus(message);
    return true;
}

int FindPlayerVehicle(const std::string &vaultKey) {
    std::string lower = vaultKey;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char character) {
                       return static_cast<char>(std::tolower(character));
                   });
    for (size_t index = 0; index < kPlayerVehicleCount; ++index) {
        for (const char *alias : kPlayerVehicles[index].vaultKeys) {
            if (lower == alias)
                return static_cast<int>(index);
        }
    }
    return -1;
}

void ValidatePlayerVehicleCatalog() {
    for (size_t left = 0; left < kPlayerVehicleCount; ++left) {
        for (size_t right = left + 1; right < kPlayerVehicleCount; ++right) {
            if (std::strcmp(
                    kPlayerVehicles[left].label,
                    kPlayerVehicles[right].label) == 0 ||
                std::strcmp(
                    *kPlayerVehicles[left].vaultKeys.begin(),
                    *kPlayerVehicles[right].vaultKeys.begin()) == 0) {
                RuntimeLog("Player vehicle catalog duplicate detected");
                return;
            }
        }
    }
    char message[96] = {};
    std::snprintf(message, sizeof(message),
                  "Player vehicle catalog validated: %zu unique cars",
                  kPlayerVehicleCount);
    RuntimeLog(message);
}

bool SelectPlayerVehicle(int index) {
    if (index < 0 || static_cast<size_t>(index) >= kPlayerVehicleCount) {
        SetStatus("Choose a stock player vehicle.", true);
        return false;
    }
    Vehicle candidate;
    if (!LoadPlayerVehicle(static_cast<size_t>(index), candidate)) {
        char message[160] = {};
        std::snprintf(message, sizeof(message),
                      "%s is not available in the loaded vault.",
                      kPlayerVehicles[index].label);
        SetStatus(message, true);
        return false;
    }
    gSelectedPlayerVehicle = index;
    return FinishPlayerScan(std::move(candidate));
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

bool GetMultiAttr(const char *collectionClass,
                  std::initializer_list<const char *> collectionNames,
                  std::initializer_list<const char *> attributes,
                  float &out) {
    for (const char *collectionName : collectionNames) {
        nfsmw_Collection *collection =
            Find(collectionClass, collectionName);
        if (!collection)
            continue;
        for (const char *attribute : attributes) {
            float value = 0.0f;
            if (GetNumeric(collection, attribute, 0, value)) {
                out = value;
                return true;
            }
        }
    }
    return false;
}

const char *const kAiCollections[] = {
    "default", "racer", "boss", "drag", "sprint", "circuit",
    "catchup", "cops", "cop", "traffic"
};

struct NumericTarget {
    nfsmw_Collection *collection;
    const char *attribute;
    float current;
};

bool SetMultiAttr(const char *collectionClass,
                  std::initializer_list<const char *> collectionNames,
                  std::initializer_list<const char *> attributes,
                  float value) {
    if (!IsSane(value))
        return false;
    std::vector<NumericTarget> targets;
    std::unordered_set<void *> uniquePointers;
    for (const char *collectionName : collectionNames) {
        nfsmw_Collection *collection =
            Find(collectionClass, collectionName);
        if (!collection)
            continue;
        for (const char *attribute : attributes) {
            float current = 0.0f;
            void *pointer = Attribute(collection, attribute);
            if (!GetNumeric(collection, attribute, 0, current) ||
                !IsWritable(pointer, sizeof(float)))
                continue;
            if (uniquePointers.insert(pointer).second)
                targets.push_back({collection, attribute, current});
        }
    }
    if (targets.empty()) {
        char message[160] = {};
        std::snprintf(message, sizeof(message),
                      "No writable %s targets found", collectionClass);
        RuntimeLog(message);
        return false;
    }
    for (const NumericTarget &target : targets) {
        if (!SetNumeric(target.collection, target.attribute, 0, value)) {
            char message[192] = {};
            std::snprintf(message, sizeof(message),
                          "Write failed for %s attribute %s",
                          collectionClass, target.attribute);
            RuntimeLog(message);
            return false;
        }
    }
    char message[160] = {};
    std::snprintf(message, sizeof(message),
                  "Applied %zu %s attribute target(s)",
                  targets.size(), collectionClass);
    RuntimeLog(message);
    return true;
}

bool GetAiAttr(std::initializer_list<const char *> attributes, float &out) {
    const char *classes[] = {"aivehicle", "racetable"};
    for (const char *collectionClass : classes) {
        for (const char *collectionName : kAiCollections) {
            if (GetMultiAttr(
                    collectionClass, {collectionName}, attributes, out))
                return true;
        }
    }
    return false;
}

bool SetAiAttr(std::initializer_list<const char *> attributes, float value) {
    bool any = false;
    const char *classes[] = {"aivehicle", "racetable"};
    for (const char *collectionClass : classes) {
        for (const char *collectionName : kAiCollections) {
            any = SetMultiAttr(
                      collectionClass, {collectionName},
                      attributes, value) || any;
        }
    }
    return any;
}

bool CanWriteAiCollection(
        const char *collectionClass,
        const char *collectionName,
        std::initializer_list<const char *> attributes) {
    nfsmw_Collection *collection =
        Find(collectionClass, collectionName);
    if (!collection)
        return false;
    for (const char *attribute : attributes) {
        if (IsWritable(
                Attribute(collection, attribute), sizeof(float)))
            return true;
    }
    return false;
}

bool CanWriteAiId(const char *id) {
    std::initializer_list<const char *> attributes;
    if (std::strcmp(id, "ai_catchup") == 0)
        attributes = {"CatchUp", "CATCH_UP"};
    else if (std::strcmp(id, "ai_integral") == 0)
        attributes = {"CatchUpIntegral", "CATCH_UP_INTEGRAL"};
    else if (std::strcmp(id, "ai_derivative") == 0)
        attributes = {"CatchUpDerivative", "CATCH_UP_DERIVATIVE"};
    else if (std::strcmp(id, "ai_spread") == 0)
        attributes = {"CatchUpSpread", "CATCH_UP_SPREAD"};
    else if (std::strcmp(id, "ai_shortcut_max") == 0)
        attributes = {"ShortcutMaxChance", "SHORTCUT_MAX_CHANCE"};
    else if (std::strcmp(id, "ai_shortcut_min") == 0)
        attributes = {"ShortcutMinChance", "SHORTCUT_MIN_CHANCE"};
    else
        return true;

    const char *classes[] = {"aivehicle", "racetable"};
    for (const char *collectionClass : classes)
        for (const char *name : kAiCollections)
            if (CanWriteAiCollection(
                    collectionClass, name, attributes))
                return true;
    return false;
}

template <size_t N>
bool GetMultiAttr(const char *collectionClass,
                  const char *const (&collectionNames)[N],
                  std::initializer_list<const char *> attributes,
                  float &out) {
    for (const char *collectionName : collectionNames) {
        if (GetMultiAttr(collectionClass, {collectionName},
                         attributes, out))
            return true;
    }
    return false;
}

template <size_t N>
bool SetMultiAttr(const char *collectionClass,
                  const char *const (&collectionNames)[N],
                  std::initializer_list<const char *> attributes,
                  float value) {
    bool any = false;
    for (const char *collectionName : collectionNames)
        any = SetMultiAttr(collectionClass, {collectionName},
                           attributes, value) || any;
    return any;
}

bool GetCopScalar(const char *attribute, bool damage, float &out) {
    for (Vehicle &cop : gCops) {
        nfsmw_Collection *collection = damage ? cop.damage : cop.pvehicle;
        if (GetNumeric(collection, attribute, 0, out))
            return true;
    }
    return false;
}

bool SetAllCopScalar(const char *const *attributes, size_t count,
                     bool damage, float value) {
    if (!IsSane(value))
        return false;
    std::vector<NumericTarget> targets;
    std::unordered_set<void *> uniquePointers;
    for (Vehicle &cop : gCops) {
        nfsmw_Collection *collection = damage ? cop.damage : cop.pvehicle;
        for (size_t index = 0; index < count; ++index) {
            float current = 0.0f;
            void *pointer = Attribute(collection, attributes[index]);
            if (!GetNumeric(collection, attributes[index], 0, current) ||
                !IsWritable(pointer, sizeof(float)))
                continue;
            if (uniquePointers.insert(pointer).second)
                targets.push_back({collection, attributes[index], current});
        }
    }
    if (targets.empty())
        return false;
    for (const NumericTarget &target : targets) {
        if (!SetNumeric(target.collection, target.attribute, 0, value))
            return false;
    }
    return true;
}

const char *const kHeatCollections[] = {
    "heatlevel1", "heatlevel2", "heatlevel3", "heatlevel4",
    "heatlevel5", "heatlevel6", "heatlevel7", "default"
};
const char *const kTrafficCollections[] = {
    "default", "traffic", "city", "highway", "coastal", "college",
    "low", "medium", "high", "pattern0", "pattern1"
};

bool GetGlobalFloat(uintptr_t address, float &out) {
    const float *value = reinterpret_cast<const float *>(address);
    if (!IsReadable(value, sizeof(float)) || !IsSane(*value))
        return false;
    out = *value;
    return true;
}

bool SetGlobalFloat(uintptr_t address, float value) {
    float *pointer = reinterpret_cast<float *>(address);
    if (!IsWritable(pointer, sizeof(float)) || !IsSane(value))
        return false;
    *pointer = value;
    return true;
}

bool GetGlobalBool(uintptr_t address, float &out) {
    const uint8_t *value = reinterpret_cast<const uint8_t *>(address);
    if (!IsReadable(value, sizeof(uint8_t)))
        return false;
    out = *value ? 1.0f : 0.0f;
    return true;
}

bool SetGlobalBool(uintptr_t address, float value) {
    uint8_t *pointer = reinterpret_cast<uint8_t *>(address);
    if (!IsWritable(pointer, sizeof(uint8_t)) || !std::isfinite(value))
        return false;
    *pointer = value >= 0.5f ? 1 : 0;
    return true;
}

struct ExternalStat {
    const char *id;
    const char *label;
    const char *description;
    bool (*get)(float &);
    bool (*set)(float);
    float step;
    bool isBoolean = false;
};

bool GetCopMass(float &out) {
    return GetCopScalar("MASS", false, out);
}
bool SetCopMass(float value) {
    const char *attributes[] = {"MASS"};
    return SetAllCopScalar(attributes, 1, false, value);
}
bool GetCopHealth(float &out) {
    return GetCopScalar("HIT_POINTS", true, out);
}
bool SetCopHealth(float value) {
    const char *attributes[] = {"HIT_POINTS"};
    return SetAllCopScalar(attributes, 1, true, value);
}
bool GetCopDamageMult(float &out) {
    if (GetMultiAttr("damagespecs",
            {"default", "cops", "cop"}, {
                "damageMultiplier", "DAMAGE_MULTIPLIER", "DamageMultiplier"
            }, out))
        return true;
    const char *attributes[] = {
        "damageMultiplier", "DAMAGE_MULTIPLIER", "DamageMultiplier"
    };
    for (Vehicle &cop : gCops) {
        for (const char *attribute : attributes)
            if (GetNumeric(cop.damage, attribute, 0, out))
                return true;
    }
    return false;
}
bool SetCopDamageMult(float value) {
    bool any = SetMultiAttr("damagespecs",
        {"default", "cops", "cop"}, {
            "damageMultiplier", "DAMAGE_MULTIPLIER", "DamageMultiplier"
        }, value);
    const char *attributes[] = {
        "damageMultiplier", "DAMAGE_MULTIPLIER", "DamageMultiplier"
    };
    return SetAllCopScalar(attributes, 3, true, value) || any;
}
bool GetCopRamMult(float &out) {
    for (const char *name : kAiCollections) {
        if (nfsmw_Collection *collection = Find("aivehicle", name)) {
            if (GetNumeric(collection, "forceMultiplier", 0, out) ||
                GetNumeric(collection, "FORCE_MULTIPLIER", 0, out) ||
                GetNumeric(collection, "ForceMultiplier", 0, out) ||
                GetNumeric(collection, "RAM_FORCE_MULT", 0, out))
                return true;
        }
    }
    const char *attributes[] = {"forceMultiplier", "FORCE_MULTIPLIER"};
    for (Vehicle &cop : gCops) {
        for (const char *attribute : attributes)
            if (GetNumeric(cop.pvehicle, attribute, 0, out))
                return true;
    }
    return false;
}
bool SetCopRamMult(float value) {
    bool any = false;
    for (const char *name : kAiCollections)
        any = SetMultiAttr("aivehicle", {name},
            {"forceMultiplier", "FORCE_MULTIPLIER",
             "ForceMultiplier", "RAM_FORCE_MULT"}, value) || any;
    const char *attributes[] = {"forceMultiplier", "FORCE_MULTIPLIER"};
    return SetAllCopScalar(attributes, 2, false, value) || any;
}
bool GetMaxHeat(float &out) {
    return GetMultiAttr("heattable",
        {kHeatCollections[0], kHeatCollections[1], kHeatCollections[2],
         kHeatCollections[3], kHeatCollections[4], kHeatCollections[5],
         kHeatCollections[6], kHeatCollections[7]},
        {"MaxHeatLevel", "MAX_HEAT_LEVEL", "maxHeatLevel", "MaxHeat"}, out);
}
bool SetMaxHeat(float value) {
    bool any = false;
    for (const char *name : kHeatCollections)
        any = SetMultiAttr("heattable", {name},
            {"MaxHeatLevel", "MAX_HEAT_LEVEL", "maxHeatLevel", "MaxHeat"},
            value) || any;
    return any;
}
bool GetCopRespawn(float &out) {
    for (const char *name : kHeatCollections) {
        if (nfsmw_Collection *collection = Find("heattable", name)) {
            if (GetNumeric(collection, "RESPAWN_TIME", 0, out) ||
                GetNumeric(collection, "RespawnTime", 0, out) ||
                GetNumeric(collection, "respawnTime", 0, out) ||
                GetNumeric(collection, "COP_RESPAWN_TIME", 0, out))
                return true;
        }
    }
    return GetMultiAttr("aivehicle", kAiCollections,
        {"RESPAWN_TIME", "RespawnTime"}, out);
}
bool SetCopRespawn(float value) {
    bool any = false;
    for (const char *name : kHeatCollections)
        any = SetMultiAttr("heattable", {name},
            {"RESPAWN_TIME", "RespawnTime",
             "respawnTime", "COP_RESPAWN_TIME"}, value) || any;
    for (const char *name : kAiCollections)
        any = SetMultiAttr("aivehicle", {name},
            {"RESPAWN_TIME", "RespawnTime"}, value) || any;
    return any;
}

const ExternalStat kPoliceStats[] = {
    {"cop_mass", "Cop mass", "Changes police vehicle mass", GetCopMass, SetCopMass, 5.0f},
    {"cop_health", "Cop health", "Changes police hit points", GetCopHealth, SetCopHealth, 0.05f},
    {"cop_damage", "Cop damage multiplier", "Scales police damage attributes", GetCopDamageMult, SetCopDamageMult, 0.1f},
    {"cop_ram", "Cop ram force multiplier", "Scales ram force without changing mass", GetCopRamMult, SetCopRamMult, 0.1f},
    {"max_heat", "Max heat level", "Maximum pursuit heat level", GetMaxHeat, SetMaxHeat, 1.0f},
    {"cop_respawn", "Cop respawn time", "Police respawn delay", GetCopRespawn, SetCopRespawn, 1.0f},
    {"disable_cops", "Disable cops", "SkipFE police spawn toggle",
        [](float &out) { return GetGlobalBool(NFSMW_GLOBAL_SkipFEDisableCops, out); },
        [](float value) { return SetGlobalBool(NFSMW_GLOBAL_SkipFEDisableCops, value); },
        1.0f, true},
};

bool GetTrafficDensity(float &out) {
    if (GetGlobalFloat(NFSMW_GLOBAL_SkipFETrafficDensity, out))
        return true;
    return GetMultiAttr("trafficpattern", kTrafficCollections,
        {"TRAFFIC_DENSITY", "TrafficDensity", "density",
         "DENSITY", "MAX_TRAFFIC_COUNT"}, out);
}
bool SetTrafficDensity(float value) {
    bool any = SetGlobalFloat(
        NFSMW_GLOBAL_SkipFETrafficDensity, value);
    for (const char *name : kTrafficCollections)
        any = SetMultiAttr("trafficpattern", {name},
            {"TRAFFIC_DENSITY", "TrafficDensity", "density",
             "DENSITY", "MAX_TRAFFIC_COUNT"}, value) || any;
    return any;
}
bool GetStreetSpeed(float &out) {
    return GetMultiAttr("trafficpattern", kTrafficCollections,
        {"SpeedStreet", "SPEED_STREET", "speedStreet", "STREET_SPEED"}, out);
}
bool SetStreetSpeed(float value) {
    bool any = false;
    for (const char *name : kTrafficCollections)
        any = SetMultiAttr("trafficpattern", {name},
            {"SpeedStreet", "SPEED_STREET",
             "speedStreet", "STREET_SPEED"}, value) || any;
    return any;
}
bool GetHighwaySpeed(float &out) {
    return GetMultiAttr("trafficpattern", kTrafficCollections,
        {"SpeedHighway", "SPEED_HIGHWAY",
         "speedHighway", "HIGHWAY_SPEED"}, out);
}
bool SetHighwaySpeed(float value) {
    bool any = false;
    for (const char *name : kTrafficCollections)
        any = SetMultiAttr("trafficpattern", {name},
            {"SpeedHighway", "SPEED_HIGHWAY",
             "speedHighway", "HIGHWAY_SPEED"}, value) || any;
    return any;
}

const ExternalStat kTrafficStats[] = {
    {"traffic_density", "Traffic density", "Overall civilian traffic count", GetTrafficDensity, SetTrafficDensity, 0.25f},
    {"disable_traffic", "Disable traffic", "SkipFE civilian spawn toggle",
        [](float &out) { return GetGlobalBool(NFSMW_GLOBAL_SkipFEDisableTraffic, out); },
        [](float value) { return SetGlobalBool(NFSMW_GLOBAL_SkipFEDisableTraffic, value); },
        1.0f, true},
    {"street_speed", "Street speed", "Civilian target speed on streets", GetStreetSpeed, SetStreetSpeed, 2.0f},
    {"highway_speed", "Highway speed", "Civilian target speed on highways", GetHighwaySpeed, SetHighwaySpeed, 2.0f},
};

bool GetAiCatchup(float &out) {
    return GetAiAttr({"CatchUp", "CATCH_UP"}, out);
}
bool SetAiCatchup(float value) {
    return SetAiAttr({"CatchUp", "CATCH_UP"}, value);
}
bool GetAiCatchupIntegral(float &out) {
    return GetAiAttr({"CatchUpIntegral", "CATCH_UP_INTEGRAL"}, out);
}
bool SetAiCatchupIntegral(float value) {
    return SetAiAttr({"CatchUpIntegral", "CATCH_UP_INTEGRAL"}, value);
}
bool GetAiCatchupDerivative(float &out) {
    return GetAiAttr({"CatchUpDerivative", "CATCH_UP_DERIVATIVE"}, out);
}
bool SetAiCatchupDerivative(float value) {
    return SetAiAttr({"CatchUpDerivative", "CATCH_UP_DERIVATIVE"}, value);
}
bool GetAiCatchupSpread(float &out) {
    return GetAiAttr({"CatchUpSpread", "CATCH_UP_SPREAD"}, out);
}
bool SetAiCatchupSpread(float value) {
    return SetAiAttr({"CatchUpSpread", "CATCH_UP_SPREAD"}, value);
}
bool GetAiShortcutMax(float &out) {
    return GetAiAttr({"ShortcutMaxChance", "SHORTCUT_MAX_CHANCE"}, out);
}
bool SetAiShortcutMax(float value) {
    return SetAiAttr({"ShortcutMaxChance", "SHORTCUT_MAX_CHANCE"}, value);
}
bool GetAiShortcutMin(float &out) {
    return GetAiAttr({"ShortcutMinChance", "SHORTCUT_MIN_CHANCE"}, out);
}
bool SetAiShortcutMin(float value) {
    return SetAiAttr({"ShortcutMinChance", "SHORTCUT_MIN_CHANCE"}, value);
}

const ExternalStat kAiRacerStats[] = {
    {"ai_catchup", "AI catchup gain", "Catch-up response strength", GetAiCatchup, SetAiCatchup, 0.05f},
    {"ai_integral", "AI catchup integral", "Accumulated catch-up correction", GetAiCatchupIntegral, SetAiCatchupIntegral, 0.05f},
    {"ai_derivative", "AI catchup derivative", "Damping of catch-up swings", GetAiCatchupDerivative, SetAiCatchupDerivative, 0.05f},
    {"ai_spread", "AI catchup spread", "Distance spread before correction", GetAiCatchupSpread, SetAiCatchupSpread, 0.05f},
    {"ai_shortcut_max", "AI shortcut max chance", "Maximum shortcut probability", GetAiShortcutMax, SetAiShortcutMax, 0.05f},
    {"ai_shortcut_min", "AI shortcut min chance", "Minimum shortcut probability", GetAiShortcutMin, SetAiShortcutMin, 0.05f},
};

constexpr size_t kPoliceStatCount =
    sizeof(kPoliceStats) / sizeof(kPoliceStats[0]);
constexpr size_t kTrafficStatCount =
    sizeof(kTrafficStats) / sizeof(kTrafficStats[0]);
constexpr size_t kAiRacerStatCount =
    sizeof(kAiRacerStats) / sizeof(kAiRacerStats[0]);

std::array<StatEdit, kPoliceStatCount> gPoliceEdits;
std::array<StatEdit, kTrafficStatCount> gTrafficEdits;
std::array<StatEdit, kAiRacerStatCount> gAiRacerEdits;
bool gAiCatchupDisabled = false;
DWORD gAiCatchupCheckTick = 0;
std::unordered_map<void *, float> gAiCatchupOriginals;

const char *const kAiCatchupAttributes[] = {
    "CatchUp", "CatchUpIntegral",
    "CatchUpDerivative", "CatchUpSpread"
};

size_t SyncAiCatchupState(bool disable, bool forceApply = false) {
    size_t targets = 0;
    size_t written = 0;
    std::unordered_set<void *> currentPointers;
    const char *classes[] = {"aivehicle", "racetable"};
    for (const char *collectionClass : classes) {
        for (const char *collectionName : kAiCollections) {
            nfsmw_Collection *collection =
                Find(collectionClass, collectionName);
            if (!collection)
                continue;
            for (const char *attribute : kAiCatchupAttributes) {
                void *raw = Attribute(collection, attribute, 0);
                float *value = static_cast<float *>(raw);
                if (!IsReadable(value, sizeof(float)) ||
                    !IsWritable(value, sizeof(float)) ||
                    !std::isfinite(*value))
                    continue;
                if (!currentPointers.insert(raw).second)
                    continue;
                ++targets;
                if (disable) {
                    auto original =
                        gAiCatchupOriginals.find(raw);
                    if (original == gAiCatchupOriginals.end())
                        original = gAiCatchupOriginals.emplace(
                            raw, *value).first;
                    if (forceApply || *value != 0.0f) {
                        *value = 0.0f;
                        ++written;
                    }
                } else {
                    auto original =
                        gAiCatchupOriginals.find(raw);
                    if (original == gAiCatchupOriginals.end())
                        continue;
                    if (*value != original->second) {
                        *value = original->second;
                        ++written;
                    }
                }
            }
        }
    }

    if (!disable) {
        for (auto entry = gAiCatchupOriginals.begin();
             entry != gAiCatchupOriginals.end();) {
            if (!currentPointers.count(entry->first))
                entry = gAiCatchupOriginals.erase(entry);
            else
                ++entry;
        }
    }

    char message[224] = {};
    std::snprintf(
        message, sizeof(message),
        "AI catch-up %s: %zu target(s), %zu changed, %zu snapshot(s)",
        disable ? "disabled" : "enabled/restored",
        targets, written, gAiCatchupOriginals.size());
    RuntimeLog(message);
    return targets;
}

void SetAiCatchupEnabled(bool enabled) {
    gAiCatchupDisabled = !enabled;
    gAiCatchupCheckTick = GetTickCount();
    const size_t targets =
        SyncAiCatchupState(!enabled, true);
    if (!enabled)
        SetStatus(targets
                      ? "AI racer catch-up disabled."
                      : "Catch-up disabled, but no AI targets are loaded yet.");
    else
        SetStatus(targets
                      ? "AI racer catch-up values restored."
                      : "Catch-up enabled; originals wait for current targets.");
}

void TickAiCatchupLifecycle() {
    if (!gAiCatchupDisabled)
        return;
    const DWORD now = GetTickCount();
    if (static_cast<LONG>(now - gAiCatchupCheckTick) < 1000)
        return;
    gAiCatchupCheckTick = now;
    SyncAiCatchupState(true, false);
}

void RefreshExternalEdits(const ExternalStat *stats, size_t count,
                          StatEdit *edits, bool captureOriginal);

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
    gSelectedCopVehicle = 0;
    RefreshExternalEdits(kPoliceStats, kPoliceStatCount,
                         gPoliceEdits.data(), true);
    RefreshTunableEdits(
        gCops[0], kCopVehicleStats, kCopVehicleStatCount,
        gCopVehicleEdits.data(), true);
    char message[128];
    std::snprintf(message, sizeof(message),
                  "Loaded %zu police vehicle collections.",
                  gCops.size());
    SetStatus(message);
}

void RefreshExternalEdits(const ExternalStat *stats, size_t count,
                          StatEdit *edits, bool captureOriginal) {
    for (size_t index = 0; index < count; ++index) {
        StatEdit &edit = edits[index];
        edit.available = stats[index].get(edit.value);
        if (std::strncmp(stats[index].id, "ai_", 3) == 0)
            edit.available =
                edit.available && CanWriteAiId(stats[index].id);
        edit.diagnostic = edit.available
            ? ""
            : "No readable/writable named collection currently resolves.";
        if (edit.available) {
            if (captureOriginal || !edit.hasOriginal)
                edit.original = edit.value;
            edit.hasOriginal = true;
        }
        edit.delta = 0.0f;
    }
}

void ApplyExternalStat(const ExternalStat &stat, StatEdit &edit,
                       bool asDelta) {
    if (!edit.available) {
        SetStatus("That value is unavailable in the loaded vault.", true);
        return;
    }
    float current = 0.0f;
    if (!stat.get(current)) {
        SetStatus("The value could no longer be read safely.", true);
        return;
    }
    const float requested =
        asDelta ? current + edit.delta : edit.value;
    if (!stat.set(requested)) {
        RuntimeLog((std::string(stat.label) +
                    ": no writable target accepted value").c_str());
        SetStatus("The value could not be written safely.", true);
        return;
    }
    float applied = requested;
    stat.get(applied);
    RuntimeLog((std::string(stat.label) +
                ": readback write succeeded").c_str());
    edit.value = applied;
    char message[160];
    std::snprintf(message, sizeof(message), "%s updated to %.4f.",
                  stat.label, applied);
    SetStatus(message);
}

void ResetExternalStat(const ExternalStat &stat, StatEdit &edit) {
    if (!edit.hasOriginal) {
        SetStatus("No scan baseline is available for that value.", true);
        return;
    }
    if (!stat.set(edit.original)) {
        SetStatus("The value could not be restored safely.", true);
        return;
    }
    edit.value = edit.original;
    edit.delta = 0.0f;
    SetStatus(std::string(stat.label) + " restored to its scan value.");
}

void ApplyVehicleTunableStat(Vehicle &vehicle,
                             const TunableStat &stat, StatEdit &edit,
                             bool asDelta) {
    if (!vehicle.pvehicle) {
        SetStatus("Scan the selected vehicle first.", true);
        return;
    }
    if (!edit.available) {
        SetStatus("That value is unavailable in the selected vehicle.", true);
        return;
    }
    float current = 0.0f;
    if (!GetTunableStat(vehicle, stat, current)) {
        SetStatus("The value could no longer be read safely.", true);
        return;
    }
    const float requested =
        asDelta ? current + edit.delta : edit.value;
    if (!SetTunableStat(vehicle, stat, requested)) {
        RuntimeLog((std::string(stat.label) +
                    ": no linked collection accepted write").c_str());
        SetStatus("The value could not be written safely.", true);
        return;
    }
    float applied = requested;
    GetTunableStat(vehicle, stat, applied);
    RuntimeLog((std::string(stat.label) +
                ": linked collection readback succeeded").c_str());
    edit.value = applied;
    char message[160];
    std::snprintf(message, sizeof(message), "%s updated to %.4f.",
                  stat.label, applied);
    SetStatus(message);
}

void ResetVehicleTunableStat(Vehicle &vehicle,
                             const TunableStat &stat, StatEdit &edit) {
    if (!edit.hasOriginal) {
        SetStatus("No scan baseline is available for that value.", true);
        return;
    }
    if (!SetTunableStat(vehicle, stat, edit.original)) {
        SetStatus("The value could not be restored safely.", true);
        return;
    }
    edit.value = edit.original;
    edit.delta = 0.0f;
    SetStatus(std::string(stat.label) + " restored to its scan value.");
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

const char *const kAppearanceKeys[kAppearanceColorCount] = {
    "Text", "WindowBackground", "ChildBackground", "FrameBackground",
    "Border", "Accent", "Button", "CheckMark"
};

ImVec4 Tinted(const ImVec4 &color, float factor) {
    return ImVec4(
        std::min(1.0f, color.x * factor),
        std::min(1.0f, color.y * factor),
        std::min(1.0f, color.z * factor),
        color.w);
}

void ApplyAppearance(const AppearanceSettings &appearance) {
    ImGuiStyle &style = ImGui::GetStyle();
    ImGuiIO &io = ImGui::GetIO();
    ImVec4 *colors = style.Colors;
    const ImVec4 &accent = appearance.colors[kAppearanceAccent];
    const ImVec4 &button = appearance.colors[kAppearanceButton];

    io.FontGlobalScale =
        std::clamp(appearance.fontScale, 0.75f, 1.5f);
    colors[ImGuiCol_Text] =
        appearance.colors[kAppearanceText];
    colors[ImGuiCol_TextDisabled] =
        Tinted(appearance.colors[kAppearanceText], 0.65f);
    colors[ImGuiCol_WindowBg] =
        appearance.colors[kAppearanceWindowBg];
    colors[ImGuiCol_ChildBg] =
        appearance.colors[kAppearanceChildBg];
    colors[ImGuiCol_PopupBg] =
        appearance.colors[kAppearanceChildBg];
    colors[ImGuiCol_FrameBg] =
        appearance.colors[kAppearanceFrameBg];
    colors[ImGuiCol_FrameBgHovered] =
        Tinted(appearance.colors[kAppearanceFrameBg], 1.3f);
    colors[ImGuiCol_FrameBgActive] =
        Tinted(appearance.colors[kAppearanceFrameBg], 1.5f);
    colors[ImGuiCol_Border] =
        appearance.colors[kAppearanceBorder];
    colors[ImGuiCol_BorderShadow] =
        ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    colors[ImGuiCol_Header] = ImVec4(
        accent.x, accent.y, accent.z, 0.70f);
    colors[ImGuiCol_HeaderHovered] = ImVec4(
        accent.x, accent.y, accent.z, 0.84f);
    colors[ImGuiCol_HeaderActive] = ImVec4(
        accent.x, accent.y, accent.z, 0.94f);
    colors[ImGuiCol_Tab] = Tinted(button, 0.9f);
    colors[ImGuiCol_TabHovered] = Tinted(accent, 0.90f);
    colors[ImGuiCol_TabSelected] = Tinted(button, 1.35f);
    colors[ImGuiCol_Button] = button;
    colors[ImGuiCol_ButtonHovered] = accent;
    colors[ImGuiCol_ButtonActive] = Tinted(accent, 1.15f);
    colors[ImGuiCol_CheckMark] =
        appearance.colors[kAppearanceCheck];
    colors[ImGuiCol_SliderGrab] = accent;
    colors[ImGuiCol_SliderGrabActive] = Tinted(accent, 1.15f);
    colors[ImGuiCol_SeparatorHovered] = accent;
    colors[ImGuiCol_ResizeGrip] =
        ImVec4(accent.x, accent.y, accent.z, 0.30f);
    colors[ImGuiCol_ResizeGripHovered] = accent;
    colors[ImGuiCol_ResizeGripActive] = Tinted(accent, 1.1f);
}

float ReadAppearanceFloat(const char *key, float fallback) {
    char text[64] = {};
    if (!GetPrivateProfileStringA(
            "Appearance", key, "", text, sizeof(text),
            gAppearanceIniPath.c_str()) || !*text)
        return fallback;
    char *end = nullptr;
    const float value = std::strtof(text, &end);
    return end != text && std::isfinite(value) ? value : fallback;
}

ImVec4 ReadAppearanceColor(
        const char *key, const ImVec4 &fallback) {
    char text[128] = {};
    if (!GetPrivateProfileStringA(
            "Appearance", key, "", text, sizeof(text),
            gAppearanceIniPath.c_str()) || !*text)
        return fallback;
    float red = fallback.x;
    float green = fallback.y;
    float blue = fallback.z;
    float alpha = fallback.w;
    if (std::sscanf(text, "%f,%f,%f,%f",
                    &red, &green, &blue, &alpha) != 4)
        return fallback;
    if (!std::isfinite(red) || !std::isfinite(green) ||
        !std::isfinite(blue) || !std::isfinite(alpha))
        return fallback;
    return ImVec4(
        std::clamp(red, 0.0f, 1.0f),
        std::clamp(green, 0.0f, 1.0f),
        std::clamp(blue, 0.0f, 1.0f),
        std::clamp(alpha, 0.0f, 1.0f));
}

void LoadAppearanceSettings() {
    EnsureConfigPaths();
    if (gAppearanceLoaded)
        return;
    gAppearance = gAppearanceDefaults;
    gAppearance.fontScale = std::clamp(
        ReadAppearanceFloat("FontScale", gAppearance.fontScale),
        0.75f, 1.5f);
    for (int index = 0; index < kAppearanceColorCount; ++index)
        gAppearance.colors[index] = ReadAppearanceColor(
            kAppearanceKeys[index], gAppearance.colors[index]);
    gPendingAppearance = gAppearance;
    gAppearanceLoaded = true;
}

bool SaveAppearanceSettings() {
    EnsureConfigPaths();
    char value[128] = {};
    std::snprintf(value, sizeof(value), "%.4f", gAppearance.fontScale);
    bool ok = WritePrivateProfileStringA(
        "Appearance", "FontScale", value,
        gAppearanceIniPath.c_str()) != FALSE;
    for (int index = 0; index < kAppearanceColorCount; ++index) {
        const ImVec4 &color = gAppearance.colors[index];
        std::snprintf(value, sizeof(value), "%.4f,%.4f,%.4f,%.4f",
                      color.x, color.y, color.z, color.w);
        ok = WritePrivateProfileStringA(
                 "Appearance", kAppearanceKeys[index], value,
                 gAppearanceIniPath.c_str()) != FALSE && ok;
    }
    return ok;
}

bool ApplyPendingAppearance() {
    gPendingAppearance.fontScale =
        std::clamp(gPendingAppearance.fontScale, 0.75f, 1.5f);
    gAppearance = gPendingAppearance;
    ApplyAppearance(gAppearance);
    return SaveAppearanceSettings();
}

void RestoreDefaultAppearance() {
    gPendingAppearance = gAppearanceDefaults;
    gAppearance = gAppearanceDefaults;
    ApplyAppearance(gAppearance);
}

void ToggleOverlay(const char *source) {
    LONG previous = gVisible;
    for (;;) {
        const LONG next = previous ? 0 : 1;
        const LONG observed =
            InterlockedCompareExchange(&gVisible, next, previous);
        if (observed == previous) {
            gLastF11ToggleTick = GetTickCount();
            if (next)
                InterlockedExchange(&gDetailedFrameLogs, 4);
            char message[160] = {};
            std::snprintf(message, sizeof(message),
                          "%s: F11 overlay %s",
                          source, next ? "visible" : "hidden");
            RuntimeLog(message);
            if (next)
                SetStatus("Overlay open. Press F11 again to return to the game.");
            return;
        }
        previous = observed;
    }
}

void HandleF11State(bool down, bool repeat, const char *source) {
    if (!down) {
        InterlockedExchange(&gF11Down, 0);
        return;
    }
    if (repeat)
        return;
    const DWORD now = GetTickCount();
    if (gLastF11ToggleTick &&
        static_cast<LONG>(now - gLastF11ToggleTick) < 300)
        return;
    if (InterlockedCompareExchange(&gF11Down, 1, 0) == 0)
        ToggleOverlay(source);
}

LRESULT CALLBACK OverlayWndProc(HWND window, UINT message,
                                WPARAM wParam, LPARAM lParam) {
    if (!gShuttingDown &&
        (message == WM_KEYDOWN || message == WM_SYSKEYDOWN ||
         message == WM_KEYUP || message == WM_SYSKEYUP) &&
        wParam == VK_F11) {
        InterlockedExchange(&gWndProcSawF11, 1);
        const bool down =
            message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
        HandleF11State(
            down, down && ((static_cast<ULONG_PTR>(lParam) & (1u << 30)) != 0),
            "WndProc");
        return 1;
    }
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
    ApplyAppearance(gAppearance);
}

bool IsCurrentProcessWindow(HWND window) {
    if (!window || !IsWindow(window))
        return false;
    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    return processId == GetCurrentProcessId();
}

HWND ResolveRenderWindow(IDirect3DDevice9 *device) {
    D3DDEVICE_CREATION_PARAMETERS creation{};
    if (SUCCEEDED(device->GetCreationParameters(&creation)) &&
        IsCurrentProcessWindow(creation.hFocusWindow))
        return creation.hFocusWindow;

    IDirect3DSwapChain9 *swapChain = nullptr;
    if (SUCCEEDED(device->GetSwapChain(0, &swapChain)) && swapChain) {
        D3DPRESENT_PARAMETERS parameters{};
        const HRESULT result = swapChain->GetPresentParameters(&parameters);
        swapChain->Release();
        if (SUCCEEDED(result) &&
            IsCurrentProcessWindow(parameters.hDeviceWindow))
            return parameters.hDeviceWindow;
    }

    HWND foreground = GetForegroundWindow();
    return IsCurrentProcessWindow(foreground) ? foreground : nullptr;
}

void RemoveInputHooks() {
    gKeyboardThread = 0;
    if (gWindowHooked && gWindow && gOriginalWndProc) {
        const WNDPROC current = reinterpret_cast<WNDPROC>(
            GetWindowLongPtrA(gWindow, GWLP_WNDPROC));
        if (current == &OverlayWndProc)
            SetWindowLongPtrA(gWindow, GWLP_WNDPROC,
                              reinterpret_cast<LONG_PTR>(gOriginalWndProc));
        else
            RuntimeLog("Win32 subclass changed by another owner; not restoring");
    }
    gWindowHooked = false;
    gOriginalWndProc = nullptr;
}

void InstallInputHooks(HWND window) {
    gWindow = window;
    InterlockedExchange(&gWndProcSawF11, 0);
    gLastF11ToggleTick = 0;
    SetLastError(ERROR_SUCCESS);
    gOriginalWndProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrA(window, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(&OverlayWndProc)));
    if (gOriginalWndProc) {
        gWindowHooked = true;
        RuntimeLog("Win32 window subclass installed");
    } else {
        char message[128] = {};
        std::snprintf(message, sizeof(message),
                      "Win32 window subclass failed (error %lu)",
                      GetLastError());
        RuntimeLog(message);
    }

    gKeyboardThread = GetWindowThreadProcessId(window, nullptr);
    char message[192] = {};
    std::snprintf(message, sizeof(message),
                  "WndProc is authoritative F11 source hwnd=0x%p thread=%lu; "
                  "async fallback is active only until first WndProc F11",
                  window, gKeyboardThread);
    RuntimeLog(message);
}

struct LoadingIndicatorVertex {
    float x;
    float y;
    float z;
    float rhw;
    D3DCOLOR color;
};

bool EnterOverlayScene(IDirect3DDevice9 *device, bool &ownsScene) {
    ownsScene = false;
    if (!gRenderFromPresent)
        return true;
    const HRESULT result = device->BeginScene();
    if (FAILED(result)) {
        if (!gLoadingIndicatorLogged) {
            char message[128] = {};
            std::snprintf(message, sizeof(message),
                          "Present overlay BeginScene failed hr=0x%08X",
                          static_cast<unsigned>(result));
            RuntimeLog(message);
        }
        return false;
    }
    ownsScene = true;
    return true;
}

void LeaveOverlayScene(IDirect3DDevice9 *device, bool ownsScene) {
    if (!ownsScene)
        return;
    const HRESULT result = device->EndScene();
    if (FAILED(result))
        RuntimeLog("Present overlay EndScene failed");
}

void DrawLoadingIndicator(IDirect3DDevice9 *device) {
    bool ownsScene = false;
    if (!EnterOverlayScene(device, ownsScene))
        return;
    IDirect3DStateBlock9 *state = nullptr;
    if (FAILED(device->CreateStateBlock(D3DSBT_ALL, &state)) || !state) {
        LeaveOverlayScene(device, ownsScene);
        return;
    }
    state->Capture();

    D3DVIEWPORT9 viewport{};
    if (FAILED(device->GetViewport(&viewport))) {
        state->Apply();
        state->Release();
        LeaveOverlayScene(device, ownsScene);
        return;
    }

    const float center = static_cast<float>(viewport.X + viewport.Width / 2);
    const float top = static_cast<float>(viewport.Y + 12);
    const D3DCOLOR colors[] = {
        D3DCOLOR_ARGB(240, 0, 210, 255),
        D3DCOLOR_ARGB(240, 255, 145, 0),
        D3DCOLOR_ARGB(240, 0, 210, 255)
    };

    device->SetPixelShader(nullptr);
    device->SetVertexShader(nullptr);
    device->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    device->SetRenderState(D3DRS_ZENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device->SetTexture(0, nullptr);

    for (int index = 0; index < 3; ++index) {
        const float left = center - 39.0f + index * 28.0f;
        const float bottom = top + 9.0f;
        const LoadingIndicatorVertex vertices[] = {
            {left, top, 0.0f, 1.0f, colors[index]},
            {left + 22.0f, top, 0.0f, 1.0f, colors[index]},
            {left + 22.0f, bottom, 0.0f, 1.0f, colors[index]},
            {left, top, 0.0f, 1.0f, colors[index]},
            {left + 22.0f, bottom, 0.0f, 1.0f, colors[index]},
            {left, bottom, 0.0f, 1.0f, colors[index]},
        };
        device->DrawPrimitiveUP(
            D3DPT_TRIANGLELIST, 2, vertices,
            sizeof(LoadingIndicatorVertex));
    }

    state->Apply();
    state->Release();
    LeaveOverlayScene(device, ownsScene);
    if (!gLoadingIndicatorLogged) {
        RuntimeLog("D3D loading indicator drawn before ImGui backend ready");
        gLoadingIndicatorLogged = true;
    }
}

void DrawFatalIndicator(IDirect3DDevice9 *device) {
    bool ownsScene = false;
    if (!EnterOverlayScene(device, ownsScene))
        return;
    IDirect3DStateBlock9 *state = nullptr;
    if (FAILED(device->CreateStateBlock(D3DSBT_ALL, &state)) || !state) {
        LeaveOverlayScene(device, ownsScene);
        return;
    }
    state->Capture();
    const LoadingIndicatorVertex box[] = {
        {12.0f, 12.0f, 0.0f, 1.0f, D3DCOLOR_ARGB(235, 180, 20, 20)},
        {32.0f, 12.0f, 0.0f, 1.0f, D3DCOLOR_ARGB(235, 180, 20, 20)},
        {32.0f, 32.0f, 0.0f, 1.0f, D3DCOLOR_ARGB(235, 180, 20, 20)},
        {12.0f, 12.0f, 0.0f, 1.0f, D3DCOLOR_ARGB(235, 180, 20, 20)},
        {32.0f, 32.0f, 0.0f, 1.0f, D3DCOLOR_ARGB(235, 180, 20, 20)},
        {12.0f, 32.0f, 0.0f, 1.0f, D3DCOLOR_ARGB(235, 180, 20, 20)},
    };
    device->SetPixelShader(nullptr);
    device->SetVertexShader(nullptr);
    device->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    device->SetRenderState(D3DRS_ZENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device->SetTexture(0, nullptr);
    device->DrawPrimitiveUP(
        D3DPT_TRIANGLELIST, 2, box, sizeof(LoadingIndicatorVertex));
    state->Apply();
    state->Release();
    LeaveOverlayScene(device, ownsScene);
}

bool CreateImGuiContext(HWND window, IDirect3DDevice9 *device,
                        bool useEmbeddedFont) {
    EnsureConfigPaths();
    LoadAppearanceSettings();
    LoadLayoutSettings();
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = gImGuiIniPath.c_str();
    io.LogFilename = nullptr;
    if (useEmbeddedFont) {
        ImFontConfig fontConfig;
        fontConfig.FontDataOwnedByAtlas = false;
        fontConfig.OversampleH = 1;
        fontConfig.OversampleV = 1;
        fontConfig.PixelSnapH = true;
        ImFont *font = io.Fonts->AddFontFromMemoryTTF(
            nfsmw_droid_sans_ttf,
            static_cast<int>(nfsmw_droid_sans_ttf_size),
            16.0f, &fontConfig, io.Fonts->GetGlyphRangesDefault());
        if (!font) {
            RuntimeLog("Droid Sans atlas registration failed");
            ImGui::DestroyContext();
            return false;
        }
    } else {
        io.Fonts->AddFontDefault();
    }
    ConfigureStyle();

    if (!ImGui_ImplWin32_Init(window) || !ImGui_ImplDX9_Init(device)) {
        RuntimeLog("ImGui platform/renderer initialization failed");
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return false;
    }
    if (!ImGui_ImplDX9_CreateDeviceObjects()) {
        RuntimeLog(useEmbeddedFont
                       ? "Droid Sans DX9 font texture creation failed"
                       : "Default font DX9 texture creation failed");
        ImGui_ImplDX9_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return false;
    }
    gFontTextureReady =
        static_cast<uintptr_t>(ImGui::GetIO().Fonts->TexID) != 0;
    if (!gFontTextureReady) {
        RuntimeLog("ImGui font texture created without a DX9 texture ID");
        ImGui_ImplDX9_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return false;
    }
    return true;
}

bool InitializeOverlay(IDirect3DDevice9 *device) {
    if (gImGuiInitialized)
        return device == gDevice;
    if (device == gInitFailedDevice) {
        if (!gDuplicateInitLogged) {
            RuntimeLog("ImGui duplicate init suppressed for the same device");
            gDuplicateInitLogged = true;
        }
        return false;
    }
    gInitFailedDevice = device;

    HWND window = ResolveRenderWindow(device);
    if (!window) {
        if (!gInitFailureLogged) {
            RuntimeLog("ImGui init failed: no in-process D3D9 window");
            gInitFailureLogged = true;
        }
        return false;
    }

    IMGUI_CHECKVERSION();
    if (!CreateImGuiContext(window, device, true)) {
        RuntimeLog("Retrying ImGui with known-working default font");
        if (!CreateImGuiContext(window, device, false)) {
            if (!gInitFailureLogged) {
                RuntimeLog("ImGui init failed for both font paths");
                gInitFailureLogged = true;
            }
            return false;
        }
        gUsingDefaultFontFallback = true;
    } else {
        gUsingDefaultFontFallback = false;
    }

    gDevice = device;
    InstallInputHooks(window);
    gImGuiInitialized = true;
    gInitFailedDevice = nullptr;
    gInitFailureLogged = false;
    gDuplicateInitLogged = false;
    char message[160] = {};
    std::snprintf(message, sizeof(message),
                  "ImGui Win32/DX9 initialized hwnd=0x%p device=0x%p "
                  "font=%s tex=0x%p",
                  window, device,
                  gUsingDefaultFontFallback ? "default" : "DroidSans",
                  reinterpret_cast<void *>(
                      static_cast<uintptr_t>(
                          ImGui::GetIO().Fonts->TexID)));
    RuntimeLog(message);
    return true;
}

void PollHotkey() {
    if (gWndProcSawF11)
        return;
    const bool down = (GetAsyncKeyState(VK_F11) & 0x8000) != 0;
    HandleF11State(down, false, "GetAsyncKeyState");
}

void DrawTunableTable(const char *tableId,
                      const TunableStat *stats, size_t count,
                      StatEdit *edits, Vehicle *vehicle = &gPlayer) {
    const ImGuiTableFlags flags =
        ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter |
        ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_BordersInnerV |
        ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingFixedFit;
    if (ImGui::BeginTable(tableId, 4,
                          flags)) {
        ImGui::TableSetupColumn("Stat",
            ImGuiTableColumnFlags_WidthFixed, 210.0f);
        ImGui::TableSetupColumn("Value",
            ImGuiTableColumnFlags_WidthFixed, 140.0f);
        ImGui::TableSetupColumn("Delta",
            ImGuiTableColumnFlags_WidthFixed, 140.0f);
        ImGui::TableSetupColumn("Actions",
            ImGuiTableColumnFlags_WidthFixed, 220.0f);
        ImGui::TableHeadersRow();

        for (size_t index = 0; index < count; ++index) {
            StatEdit &edit = edits[index];
            const TunableStat &stat = stats[index];
            ImGui::PushID(static_cast<int>(index));
            ImGui::TableNextRow(
                ImGuiTableRowFlags_None, TableRowHeight(tableId));
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(stat.label);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "%s%s%s", stat.description,
                    edit.diagnostic.empty() ? "" : "\n\nUnavailable: ",
                    edit.diagnostic.c_str());
            ImGui::TableSetColumnIndex(1);
            ImGui::BeginDisabled(!edit.available);
            ImGui::PushItemWidth(-1.0f);
            ImGui::InputFloat("##value", &edit.value, 0.0f, 0.0f, "%.4f");
            ImGui::TableSetColumnIndex(2);
            ImGui::InputFloat("##delta", &edit.delta, 0.0f, 0.0f, "%.4f");
            ImGui::PopItemWidth();
            ImGui::TableSetColumnIndex(3);
            if (ImGui::Button("Set"))
                ApplyVehicleTunableStat(
                    *vehicle, stat, edit, false);
            ImGui::SameLine();
            if (ImGui::Button("Add"))
                ApplyVehicleTunableStat(
                    *vehicle, stat, edit, true);
            ImGui::SameLine();
            if (ImGui::Button("Reset"))
                ResetVehicleTunableStat(
                    *vehicle, stat, edit);
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    DrawRowResizeHandle(tableId);
}

void DrawOverviewTable() {
    constexpr const char *tableId = "quick_player_stats";
    const ImGuiTableFlags flags =
        ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter |
        ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_BordersInnerV |
        ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingFixedFit;
    if (ImGui::BeginTable(tableId, 4, flags)) {
        ImGui::TableSetupColumn("Quick stat",
            ImGuiTableColumnFlags_WidthFixed, 210.0f);
        ImGui::TableSetupColumn("Value",
            ImGuiTableColumnFlags_WidthFixed, 140.0f);
        ImGui::TableSetupColumn("Delta",
            ImGuiTableColumnFlags_WidthFixed, 140.0f);
        ImGui::TableSetupColumn("Actions",
            ImGuiTableColumnFlags_WidthFixed, 200.0f);
        ImGui::TableHeadersRow();
        for (size_t index = 0; index < kStatCount; ++index) {
            StatEdit &edit = gPlayerEdits[index];
            ImGui::PushID(static_cast<int>(index));
            ImGui::TableNextRow(
                ImGuiTableRowFlags_None, TableRowHeight(tableId));
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(kStats[index].label);
            ImGui::TableSetColumnIndex(1);
            ImGui::BeginDisabled(!edit.available);
            ImGui::PushItemWidth(-1.0f);
            ImGui::InputFloat("##value", &edit.value, 0.0f, 0.0f, "%.4f");
            ImGui::TableSetColumnIndex(2);
            ImGui::InputFloat("##delta", &edit.delta, 0.0f, 0.0f, "%.4f");
            ImGui::PopItemWidth();
            ImGui::TableSetColumnIndex(3);
            if (ImGui::Button("Set"))
                ApplyPlayerStat(index, false);
            ImGui::SameLine();
            if (ImGui::Button("Add"))
                ApplyPlayerStat(index, true);
            ImGui::EndDisabled();
            ImGui::PopID();
        }

        ImGui::PushID("brakes");
        ImGui::TableNextRow(
            ImGuiTableRowFlags_None, TableRowHeight(tableId));
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted("Braking strength");
        ImGui::TableSetColumnIndex(1);
        ImGui::BeginDisabled(!gBrakeEdit.available);
        ImGui::PushItemWidth(-1.0f);
        ImGui::InputFloat("##value", &gBrakeEdit.value, 0.0f, 0.0f, "%.4f");
        ImGui::TableSetColumnIndex(2);
        ImGui::InputFloat("##delta", &gBrakeEdit.delta, 0.0f, 0.0f, "%.4f");
        ImGui::PopItemWidth();
        ImGui::TableSetColumnIndex(3);
        if (ImGui::Button("Set")) {
            if (SetBrakes(gPlayer, gBrakeEdit.value)) {
                GetBrakes(gPlayer, gBrakeEdit.value);
                SetStatus("Braking strength updated.");
            } else {
                SetStatus("Braking strength could not be written safely.", true);
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Add")) {
            float current = 0.0f;
            if (!GetBrakes(gPlayer, current) ||
                !SetBrakes(gPlayer, current + gBrakeEdit.delta)) {
                SetStatus("Braking strength could not be updated.", true);
            } else {
                GetBrakes(gPlayer, gBrakeEdit.value);
                SetStatus("Braking strength delta applied.");
            }
        }
        ImGui::EndDisabled();
        ImGui::PopID();
        ImGui::EndTable();
    }
    DrawRowResizeHandle(tableId);
    ImGui::TextWrapped(
        "Quick controls retain the original mass, acceleration, grip, steering, "
        "final-gear, and braking workflow. Detailed category tabs expose the "
        "complete reference stat set.");
}

void DrawPlayerTab() {
    ImGui::TextUnformatted("Player vehicle");
    ImGui::Separator();
    if (!gTriedAutoPlayerVehicle) {
        gTriedAutoPlayerVehicle = true;
        const std::string detected = VehicleNameFromGame();
        const int detectedIndex = FindPlayerVehicle(detected);
        if (detectedIndex >= 0)
            SelectPlayerVehicle(detectedIndex);
    }
    const char *preview = gSelectedPlayerVehicle >= 0
        ? kPlayerVehicles[gSelectedPlayerVehicle].label
        : "Select a stock player vehicle";
    ImGui::SetNextItemWidth(360.0f);
    if (ImGui::BeginCombo("Stock vehicle", preview)) {
        for (size_t index = 0; index < kPlayerVehicleCount; ++index) {
            const bool selected =
                gSelectedPlayerVehicle == static_cast<int>(index);
            if (ImGui::Selectable(
                    kPlayerVehicles[index].label, selected)) {
                SelectPlayerVehicle(static_cast<int>(index));
            }
            if (selected)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!gPlayer.pvehicle);
    if (ImGui::Button("Reload values"))
        RefreshAllPlayerEdits(false);
    ImGui::EndDisabled();

    ImGui::TextWrapped(
        "The dropdown resolves each friendly car name through its ordered, "
        "known vault aliases. Reset uses values captured for that selection.");
    if (!gPlayer.pvehicle) {
        ImGui::TextDisabled("No vehicle loaded.");
        return;
    }
    ImGui::Text("Loaded: %s", gPlayer.name.c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(true);
    ImGui::Button("Reset vehicle");
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip(
            "Disabled: the bundled SDK exposes ResetCar::Construct, but no "
            "verified command that safely resets the active player vehicle.");

    if (ImGui::BeginTabBar("player_categories")) {
        if (ImGui::BeginTabItem("Overview")) {
            DrawOverviewTable();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Chassis")) {
            DrawTunableTable("chassis_stats", kChassisStats,
                             kChassisStatCount, gChassisEdits.data());
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Suspension")) {
            if (ImGui::Button("Rescan linked suspension")) {
                Vehicle refreshed;
                if (LoadVehicle(gPlayer.vaultKey, refreshed)) {
                    gPlayer = std::move(refreshed);
                } else {
                    SetStatus("Suspension collection reload failed.", true);
                }
                RefreshTunableEdits(
                    gPlayer, kSuspensionStats, kSuspensionStatCount,
                    gSuspensionEdits.data(), false);
                SetStatus("Linked suspension collections rescanned.");
            }
            ImGui::TextWrapped(
                "Hover a gray row to see the resolution reason. Fallbacks: "
                "pvehicle suspension refs, exact vehicle collection, default, "
                "then player.");
            DrawTunableTable("suspension_stats", kSuspensionStats,
                             kSuspensionStatCount, gSuspensionEdits.data());
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Handling")) {
            DrawTunableTable("handling_stats", kHandlingStats,
                             kHandlingStatCount, gHandlingEdits.data());
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Engine")) {
            DrawTunableTable("engine_stats", kEngineStats,
                             kEngineStatCount, gEngineEdits.data());
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Transmission")) {
            DrawTunableTable("transmission_stats", kTransmissionStats,
                             kTransmissionStatCount, gTransmissionEdits.data());
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Turbo")) {
            DrawTunableTable("turbo_stats", kTurboStats,
                             kTurboStatCount, gTurboEdits.data());
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
}

void DrawExternalTable(const char *tableId,
                       const ExternalStat *stats, size_t count,
                       StatEdit *edits) {
    const ImGuiTableFlags flags =
        ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter |
        ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_BordersInnerV |
        ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingFixedFit;
    if (ImGui::BeginTable(tableId, 4, flags)) {
        ImGui::TableSetupColumn("Control",
            ImGuiTableColumnFlags_WidthFixed, 210.0f);
        ImGui::TableSetupColumn("Value",
            ImGuiTableColumnFlags_WidthFixed, 140.0f);
        ImGui::TableSetupColumn("Delta",
            ImGuiTableColumnFlags_WidthFixed, 140.0f);
        ImGui::TableSetupColumn("Actions",
            ImGuiTableColumnFlags_WidthFixed, 190.0f);
        ImGui::TableHeadersRow();
        for (size_t index = 0; index < count; ++index) {
            const ExternalStat &stat = stats[index];
            StatEdit &edit = edits[index];
            ImGui::PushID(static_cast<int>(index));
            ImGui::TableNextRow(
                ImGuiTableRowFlags_None, TableRowHeight(tableId));
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(stat.label);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "%s%s%s", stat.description,
                    edit.diagnostic.empty() ? "" : "\n\nUnavailable: ",
                    edit.diagnostic.c_str());
            ImGui::TableSetColumnIndex(1);
            ImGui::BeginDisabled(!edit.available);
            if (stat.isBoolean) {
                bool enabled = edit.value >= 0.5f;
                if (ImGui::Checkbox("##enabled", &enabled)) {
                    edit.value = enabled ? 1.0f : 0.0f;
                    ApplyExternalStat(stat, edit, false);
                }
                ImGui::TableSetColumnIndex(2);
                ImGui::TextDisabled("boolean");
                ImGui::TableSetColumnIndex(3);
                ImGui::TextDisabled("applies immediately");
            } else {
                ImGui::PushItemWidth(-1.0f);
                ImGui::InputFloat("##value", &edit.value, 0.0f, 0.0f, "%.4f");
                ImGui::TableSetColumnIndex(2);
                ImGui::InputFloat("##delta", &edit.delta, 0.0f, 0.0f, "%.4f");
                ImGui::PopItemWidth();
                ImGui::TableSetColumnIndex(3);
                if (ImGui::Button("Set"))
                    ApplyExternalStat(stat, edit, false);
                ImGui::SameLine();
                if (ImGui::Button("Add"))
                    ApplyExternalStat(stat, edit, true);
                ImGui::SameLine();
                if (ImGui::Button("Reset"))
                    ResetExternalStat(stat, edit);
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    DrawRowResizeHandle(tableId);
}

void DrawPoliceTab() {
    ImGui::TextUnformatted("Police and pursuit");
    ImGui::Separator();
    if (ImGui::Button("Scan police collections"))
        ScanPolice();
    ImGui::SameLine();
    ImGui::TextDisabled("%zu loaded", gCops.size());
    ImGui::SameLine();
    if (ImGui::Button("Reload values"))
        RefreshExternalEdits(kPoliceStats, kPoliceStatCount,
                             gPoliceEdits.data(), false);

    if (gCops.empty())
        ImGui::TextDisabled("Scan police collections to enable cop-specific values.");
    DrawExternalTable("police_stats", kPoliceStats,
                      kPoliceStatCount, gPoliceEdits.data());
    ImGui::TextWrapped(
        "Bulk police writes update every readable/writable matching attribute. "
        "Shared collection pointers are deduplicated and prevalidated.");

    ImGui::Spacing();
    ImGui::TextUnformatted("Selected cop vehicle");
    if (!gCops.empty()) {
        if (gSelectedCopVehicle < 0 ||
            static_cast<size_t>(gSelectedCopVehicle) >= gCops.size())
            gSelectedCopVehicle = 0;
        ImGui::SetNextItemWidth(280.0f);
        if (ImGui::BeginCombo(
                "Cop collection",
                gCops[gSelectedCopVehicle].name.c_str())) {
            for (size_t index = 0; index < gCops.size(); ++index) {
                const bool selected =
                    gSelectedCopVehicle == static_cast<int>(index);
                if (ImGui::Selectable(
                        gCops[index].name.c_str(), selected)) {
                    gSelectedCopVehicle = static_cast<int>(index);
                    RefreshTunableEdits(
                        gCops[index], kCopVehicleStats,
                        kCopVehicleStatCount,
                        gCopVehicleEdits.data(), true);
                }
                if (selected)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("Reload cop vehicle")) {
            RefreshTunableEdits(
                gCops[gSelectedCopVehicle], kCopVehicleStats,
                kCopVehicleStatCount, gCopVehicleEdits.data(), false);
        }
        DrawTunableTable(
            "cop_vehicle_stats", kCopVehicleStats,
            kCopVehicleStatCount, gCopVehicleEdits.data(),
            &gCops[gSelectedCopVehicle]);
        ImGui::TextWrapped(
            "Rows marked unavailable are not written. Values map only to "
            "explicitly linked pvehicle, engine, tires, transmission, "
            "induction, or damage collections for the selected cop.");
    }

    if (ImGui::BeginTable("cop_stats", 3,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders |
                          ImGuiTableFlags_Resizable |
                          ImGuiTableFlags_SizingFixedFit |
                          ImGuiTableFlags_ScrollY, ImVec2(0.0f, 220.0f))) {
        ImGui::TableSetupColumn(
            "Collection", ImGuiTableColumnFlags_WidthFixed, 220.0f);
        ImGui::TableSetupColumn(
            "Mass", ImGuiTableColumnFlags_WidthFixed, 140.0f);
        ImGui::TableSetupColumn(
            "Health", ImGuiTableColumnFlags_WidthFixed, 140.0f);
        ImGui::TableHeadersRow();
        for (Vehicle &cop : gCops) {
            float mass = 0.0f;
            float health = 0.0f;
            const bool hasMass = GetScalar(cop.pvehicle, "MASS", mass);
            const bool hasHealth =
                GetScalar(cop.damage, "HIT_POINTS", health);
            ImGui::TableNextRow(
                ImGuiTableRowFlags_None, TableRowHeight("cop_stats"));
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
    DrawRowResizeHandle("cop_stats");
    ImGui::TextWrapped(
        "Shared attribute collections are updated only once. Effects apply "
        "when the relevant vehicle is spawned again.");
}

void DrawAiRacersTab() {
    ImGui::TextUnformatted("AI racers");
    ImGui::Separator();
    bool enabled = !gAiCatchupDisabled;
    if (ImGui::Checkbox("Enable AI racer catch-up", &enabled))
        SetAiCatchupEnabled(enabled);
    ImGui::TextWrapped(
        "Disabling snapshots and zeros CatchUp, CatchUpIntegral, "
        "CatchUpDerivative, and CatchUpSpread in all currently resolved "
        "aivehicle/racetable collections. New race targets are detected and "
        "updated once as they appear. Enabling restores every snapshot.");
    if (ImGui::Button("Rescan catch-up targets"))
        SyncAiCatchupState(gAiCatchupDisabled, true);
    ImGui::SameLine();
    ImGui::TextDisabled(
        "%zu remembered target value(s)",
        gAiCatchupOriginals.size());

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

void DrawTrafficTab() {
    ImGui::TextUnformatted("Traffic");
    ImGui::Separator();
    if (!gTrafficEdits[0].hasOriginal)
        RefreshExternalEdits(kTrafficStats, kTrafficStatCount,
                             gTrafficEdits.data(), true);
    if (ImGui::Button("Reload traffic values")) {
        RefreshExternalEdits(kTrafficStats, kTrafficStatCount,
                             gTrafficEdits.data(), false);
        ReadWorldSettings();
    }
    DrawExternalTable("traffic_stats", kTrafficStats,
                      kTrafficStatCount, gTrafficEdits.data());
    ImGui::TextWrapped(
        "Traffic density and disable controls target both the SkipFE global "
        "and available traffic-pattern attributes. Street/highway speed "
        "attributes are applied to every matching loaded collection.");
}

void DrawPaintTab() {
    ImGui::TextUnformatted("Paint and window tint");
    ImGui::Separator();
    ImGui::TextWrapped(
        "The bundled SDK verifies RideInfo car-part slots for BasePaint and "
        "WindowTint, but it does not expose a verified live player RideInfo "
        "pointer, part-color material fields, or a refresh function. Static "
        "pvehicle collections are not game-visible customization state.");
    ImGui::Spacing();

    ImGui::BeginGroup();
    ImGui::TextUnformatted("Body paint preview");
    ImGui::ColorPicker3(
        "##body-paint", gPaintBodyColor,
        ImGuiColorEditFlags_PickerHueWheel |
        ImGuiColorEditFlags_DisplayRGB |
        ImGuiColorEditFlags_NoSidePreview);
    ImGui::ColorButton(
        "Body color preview", ImVec4(
            gPaintBodyColor[0], gPaintBodyColor[1],
            gPaintBodyColor[2], 1.0f),
        ImGuiColorEditFlags_NoTooltip, ImVec2(180.0f, 34.0f));
    ImGui::EndGroup();

    ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::TextUnformatted("Window tint preview");
    const char *const presets[] = {
        "Clear", "Light", "Medium", "Dark", "Custom"
    };
    ImGui::Combo(
        "Tint preset", &gWindowTintPreset,
        presets, sizeof(presets) / sizeof(presets[0]));
    if (gWindowTintPreset < 4) {
        const float alpha[] = {0.05f, 0.28f, 0.52f, 0.78f};
        gPaintTintColor[3] = alpha[gWindowTintPreset];
    }
    ImGui::ColorEdit4(
        "Tint color", gPaintTintColor,
        ImGuiColorEditFlags_AlphaBar |
        ImGuiColorEditFlags_DisplayRGB);
    ImGui::EndGroup();

    ImGui::BeginDisabled(true);
    if (ImGui::Button("Apply live body paint"))
        return;
    ImGui::SameLine();
    if (ImGui::Button("Apply live window tint"))
        return;
    ImGui::SameLine();
    if (ImGui::Button("Reset live paint"))
        return;
    ImGui::EndDisabled();
    ImGui::TextColored(
        ImVec4(1.0f, 0.55f, 0.20f, 1.0f),
        "Unavailable safely in the current SDK: the picker is preview-only "
        "because no verified live RideInfo/material write target is exposed.");
    ImGui::TextWrapped(
        "Verified SDK evidence: BasePaint slot 76, WindowTint slot 135, "
        "RideInfo::GetPart and SetRandomPaint exist. The CarPart structure "
        "contains hashes/part IDs, not a safe RGB/ARGB material field, and "
        "the active player's RideInfo pointer is not address-verified. "
        "Applying guessed memory values could corrupt the live renderable.");
}

void DrawAppearanceTab() {
    ImGui::TextUnformatted("Appearance");
    ImGui::Separator();
    ImGui::TextWrapped(
        "Droid Sans is embedded in the ASI and scaled at runtime. Applying "
        "font scale or colors does not rebuild the font atlas or resize/move "
        "the main window.");

    ImGui::SliderFloat("Font scale", &gPendingAppearance.fontScale,
                       0.75f, 1.5f, "%.2f");
    ImGui::TextDisabled("Base font: 18 px; displayed: %.1f px",
                       18.0f * gPendingAppearance.fontScale);

    const char *labels[kAppearanceColorCount] = {
        "Text", "Window background", "Child/popup background",
        "Input/frame background", "Border", "Accent",
        "Button", "Check mark"
    };
    if (ImGui::BeginTable("appearance_colors", 2,
                          ImGuiTableFlags_SizingFixedFit |
                          ImGuiTableFlags_Resizable |
                          ImGuiTableFlags_BordersInnerV |
                          ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn(
            "Setting", ImGuiTableColumnFlags_WidthFixed, 220.0f);
        ImGui::TableSetupColumn(
            "Color", ImGuiTableColumnFlags_WidthFixed, 260.0f);
        ImGui::TableHeadersRow();
        for (int index = 0; index < kAppearanceColorCount; ++index) {
            ImGui::PushID(index);
            ImGui::TableNextRow(
                ImGuiTableRowFlags_None,
                TableRowHeight("appearance_colors"));
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(labels[index]);
            ImGui::TableSetColumnIndex(1);
            ImGui::ColorEdit4(
                "##color",
                reinterpret_cast<float *>(
                    &gPendingAppearance.colors[index]),
                ImGuiColorEditFlags_AlphaBar |
                ImGuiColorEditFlags_AlphaPreviewHalf |
                ImGuiColorEditFlags_NoInputs);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    DrawRowResizeHandle("appearance_colors");

    if (ImGui::Button("Apply appearance")) {
        if (ApplyPendingAppearance())
            SetStatus("Appearance applied and saved beside the ASI.");
        else
            SetStatus("Appearance applied, but the config file could not be saved.",
                      true);
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset appearance defaults")) {
        RestoreDefaultAppearance();
        if (SaveAppearanceSettings()) {
            gPendingAppearance = gAppearanceDefaults;
            SetStatus("Appearance defaults restored and saved.");
        } else {
            SetStatus("Defaults restored, but the config file could not be saved.",
                      true);
        }
    }

    ImGui::Spacing();
    ImGui::TextUnformatted("Window geometry");
    ImGui::Separator();
    ImGui::Text("Position: %.0f, %.0f", gMainWindowPosition.x,
                gMainWindowPosition.y);
    ImGui::SameLine();
    ImGui::Text("Size: %.0f x %.0f", gMainWindowSize.x,
                gMainWindowSize.y);
    ImGui::TextWrapped(
        "Drag the title bar or bottom-right resize grip to change geometry. "
        "The mod never recenters or resizes it during ordinary frames, font "
        "changes, viewport changes, or D3D resets.");
    if (ImGui::Button("Save window geometry now")) {
        ImGui::SaveIniSettingsToDisk(gImGuiIniPath.c_str());
        SetStatus("Window geometry saved beside the ASI.");
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset table row heights")) {
        for (const char *tableId : kResizableTableIds)
            gTableRowHeights[tableId] = 34.0f;
        SaveLayoutSettings();
        SetStatus("Table row heights reset to defaults.");
    }
}

void DrawAboutTab() {
    ImGui::TextUnformatted("NFSMW Stat Console 2.1");
    ImGui::Separator();
    ImGui::BulletText("F11: show or hide this overlay");
    ImGui::BulletText("Mouse, typing, and keyboard navigation are active while open");
    ImGui::BulletText("Changes target the retail NFSMW attribute vault");
    ImGui::BulletText("Player: Overview, Chassis, Suspension, Handling, Engine, Transmission, Turbo");
    ImGui::BulletText("Police, AI Racers, and Traffic reference tuning pages");
    ImGui::BulletText("Reset restores player values captured during the current Scan");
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
        gHaveMainWindowGeometry
            ? gMainWindowPosition
            : ImVec2(viewport->WorkPos.x + 24.0f,
                     viewport->WorkPos.y + 28.0f),
        ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(
        gMainWindowSize, ImGuiCond_FirstUseEver);

    if (ImGui::Begin("NFSMW Stat Console##main", nullptr,
                     ImGuiWindowFlags_NoCollapse)) {
        gMainWindowPosition = ImGui::GetWindowPos();
        gMainWindowSize = ImGui::GetWindowSize();
        gHaveMainWindowGeometry = true;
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
            if (ImGui::BeginTabItem("AI Racers")) {
                DrawAiRacersTab();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Traffic")) {
                DrawTrafficTab();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Paint")) {
                DrawPaintTab();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Appearance")) {
                DrawAppearanceTab();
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
    if (InterlockedCompareExchange(&gFrameActive, 1, 0) != 0) {
        if (!gDuplicateCallbackLogged) {
            RuntimeLog("Duplicate/reentrant render callback ignored");
            gDuplicateCallbackLogged = true;
        }
        return;
    }
    struct FrameGuard {
        ~FrameGuard() { InterlockedExchange(&gFrameActive, 0); }
    } frameGuard;

    IDirect3DDevice9 *device = static_cast<IDirect3DDevice9 *>(rawDevice);
    if (!device)
        return;
    const LONG renderCount =
        InterlockedIncrement(&gRenderFrameCount);
    if (!gRenderCallbackLogged) {
        char message[160] = {};
        std::snprintf(message, sizeof(message),
                      "D3D9 first render callback received device=0x%p",
                      device);
        RuntimeLog(message);
        gRenderCallbackLogged = true;
    } else if ((renderCount % 600) == 0) {
        char message[128] = {};
        std::snprintf(message, sizeof(message),
                      "D3D9 render heartbeat frame=%ld", renderCount);
        RuntimeLog(message);
    }
    if (gImGuiInitialized && device != gDevice) {
        RuntimeLog(gVisible
                       ? "D3D9 device changed; preserving visible state"
                       : "D3D9 device changed; preserving hidden state");
        RemoveInputHooks();
        ImGui_ImplDX9_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        gImGuiInitialized = false;
        gWindowHooked = false;
        gOriginalWndProc = nullptr;
        gWindow = nullptr;
        gDevice = nullptr;
        gInitFailedDevice = nullptr;
        gDuplicateInitLogged = false;
    }
    if (!gImGuiInitialized) {
        if (!InitializeOverlay(device)) {
            if (gInitFailureLogged)
                DrawFatalIndicator(device);
            else
                DrawLoadingIndicator(device);
            return;
        }
    }
    if (device != gDevice)
        return;

    if (!gFontTextureReady ||
        static_cast<uintptr_t>(ImGui::GetIO().Fonts->TexID) == 0) {
        if (!gInitFailureLogged) {
            RuntimeLog("Overlay render skipped: DX9 font texture is unavailable");
            gInitFailureLogged = true;
        }
        DrawFatalIndicator(device);
        return;
    }

    TickAiCatchupLifecycle();
    PollHotkey();
    if (!gVisible) {
        if (gDetailedFrameLogs > 0) {
            RuntimeLog("Overlay frame skipped: menu hidden");
            InterlockedDecrement(&gDetailedFrameLogs);
        }
        return;
    }

    bool ownsScene = false;
    if (!EnterOverlayScene(device, ownsScene)) {
        RuntimeLog("Overlay frame skipped: could not enter D3D scene");
        return;
    }
    const bool traceFrame = gDetailedFrameLogs > 0;
    if (traceFrame) {
        InterlockedDecrement(&gDetailedFrameLogs);
        RuntimeLog("Overlay frame entering ImGui::NewFrame");
    }

    ImGui_ImplDX9_NewFrame();
    if (!gFontTextureReady ||
        static_cast<uintptr_t>(ImGui::GetIO().Fonts->TexID) == 0) {
        RuntimeLog("Overlay render skipped: DX9 NewFrame lost font texture");
        LeaveOverlayScene(device, ownsScene);
        DrawFatalIndicator(device);
        return;
    }
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    DrawOverlay();
    ImGui::Render();
    ImDrawData *drawData = ImGui::GetDrawData();
    const bool drawable =
        drawData && drawData->Valid && drawData->CmdListsCount > 0 &&
        drawData->TotalVtxCount > 0 && drawData->TotalIdxCount > 0;
    if (!drawable) {
        char message[192] = {};
        std::snprintf(message, sizeof(message),
                      "Overlay frame skipped after ImGui::Render: "
                      "data=%p valid=%d lists=%d vertices=%d indices=%d",
                      drawData, drawData ? drawData->Valid : 0,
                      drawData ? drawData->CmdListsCount : 0,
                      drawData ? drawData->TotalVtxCount : 0,
                      drawData ? drawData->TotalIdxCount : 0);
        RuntimeLog(message);
        LeaveOverlayScene(device, ownsScene);
        return;
    }
    if (traceFrame || !gFirstOverlayFrameLogged) {
        char message[192] = {};
        std::snprintf(message, sizeof(message),
                      "ImGui overlay frame valid=%d draw_lists=%d "
                      "vertices=%d indices=%d",
                      drawData->Valid, drawData->CmdListsCount,
                      drawData->TotalVtxCount, drawData->TotalIdxCount);
        RuntimeLog(message);
    }
    ImGui_ImplDX9_RenderDrawData(drawData);
    if (traceFrame || !gFirstOverlayFrameLogged)
        RuntimeLog(gRenderFromPresent
                       ? "ImGui DX9 DrawData submitted in owned Present scene"
                       : "ImGui DX9 DrawData submitted in active EndScene");
    if (!gFirstOverlayFrameLogged) {
        gFirstOverlayFrameLogged = true;
    }
    LeaveOverlayScene(device, ownsScene);
}

void OnReset(void *, int post) {
    if (post && gInitFailedDevice) {
        gInitFailedDevice = nullptr;
        gDuplicateInitLogged = false;
        RuntimeLog("D3D9 reset: ImGui initialization rearmed");
    }
    if (!gImGuiInitialized)
        return;
    if (!post) {
        gFontTextureReady = false;
        RuntimeLog(gVisible
                       ? "D3D9 reset: invalidating while overlay visible"
                       : "D3D9 reset: invalidating while overlay hidden");
        ImGui_ImplDX9_InvalidateDeviceObjects();
    } else {
        const bool recreated =
            ImGui_ImplDX9_CreateDeviceObjects();
        gFontTextureReady =
            recreated &&
            static_cast<uintptr_t>(
                ImGui::GetIO().Fonts->TexID) != 0;
        RuntimeLog(gFontTextureReady
                       ? "D3D9 reset: ImGui objects recreated with font texture"
                       : "D3D9 reset: ImGui object recreation failed");
    }
}

void ShutdownOverlay() {
    if (InterlockedCompareExchange(&gShuttingDown, 1, 0))
        return;

    nfsmw_d3d9_uninstall();
    RemoveInputHooks();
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
    RuntimeLog("ASI plugin main entered in speed.exe");
    ValidatePlayerVehicleCatalog();
    RuntimeLog("Overlay visibility initialized hidden; awaiting F11");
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
    nfsmw_d3d9_install_present(&OnEndScene, &OnReset, &OnD3DStatus);
    RuntimeLog("D3D9 dual Present/EndScene monitor requested");
    return NFSMW_OK;
}

extern "C" NFSMW_EXPORT void NFSMWStatConsole_Unload() {
    ShutdownOverlay();
}

extern "C" NFSMW_EXPORT int BepInExNativePlugin_Unload() {
    ShutdownOverlay();
    return NFSMW_OK;
}
