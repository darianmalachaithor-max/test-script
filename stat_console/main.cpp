/*
 * NFSMW Stat Console — ASI plugin for Need for Speed: Most Wanted (2005).
 *
 * Opens a console window at game launch. Type "help" for commands.
 *
 *   scan            find the player's vehicle and list its stats
 *   mass            (then a number, e.g. -100)  change a stat
 *   accel | grip | turn | gear   same flow for the other stats
 *   car <name>      choose the vehicle collection manually (e.g. bmwm3gtre46)
 *   police          scan the police vehicles
 *   copmass | cophealth          change police mass / health
 *
 * A stat can also be changed in one line: "mass -100".
 *
 * All values live in the engine's attribute database (vault). Edits are made
 * through Collection::GetData, so they apply to vehicles spawned after the
 * edit (restart the race/pursuit to see them on already-spawned cars).
 */

#include <nfsmw_sdk/nfsmw_sdk.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

NFSMW_PLUGIN_DECLARE("NFSMW Stat Console", "1.0.0", "darianmalachaithor-max")

namespace {

/* ---- Attribute helpers ---- */

constexpr int kTorqueCurvePoints = 9; /* engine.TORQUE[9] */

struct AxlePair { float front, rear; };
struct RefSpec  { uint32_t classKey, collKey; void *ptr; };

bool Readable(const void *p, size_t n) { return p && !IsBadReadPtr(p, n); }
bool Writable(void *p, size_t n)       { return p && !IsBadWritePtr(p, n); }

uint32_t Key(const char *s) { return nfsmw::bchunk_local(s); }

nfsmw_Collection *Find(const char *cls, const char *name) {
    return nfsmw_find_collection(cls, name);
}

/* pvehicle -> engine/tires/transmission/damagespecs live behind RefSpec attributes. */
nfsmw_Collection *Linked(nfsmw_Collection *vehicle, const char *attr) {
    const RefSpec *r = static_cast<const RefSpec *>(
        nfsmw_collection_get_data(vehicle, Key(attr), 0));
    if (!Readable(r, sizeof(RefSpec)) || !r->classKey || !r->collKey) return nullptr;
    using FindFn = nfsmw_Collection *(NFSMW_CDECL *)(uint32_t, uint32_t);
    return reinterpret_cast<FindFn>(NFSMW_FN_FindCollection)(r->classKey, r->collKey);
}

float *FloatAttr(nfsmw_Collection *c, const char *attr, int index = 0) {
    if (!c) return nullptr;
    float *p = static_cast<float *>(nfsmw_collection_get_data(c, Key(attr), index));
    return Writable(p, sizeof(float)) ? p : nullptr;
}

AxlePair *AxleAttr(nfsmw_Collection *c, const char *attr) {
    if (!c) return nullptr;
    AxlePair *p = static_cast<AxlePair *>(nfsmw_collection_get_data(c, Key(attr), 0));
    return Writable(p, sizeof(AxlePair)) ? p : nullptr;
}

/* ---- Stats ---- */

struct Vehicle {
    std::string name;
    nfsmw_Collection *pvehicle = nullptr;
    nfsmw_Collection *engine = nullptr, *tires = nullptr,
                     *transmission = nullptr, *damage = nullptr;
};

bool LoadVehicle(const std::string &name, Vehicle &v) {
    v = Vehicle();
    v.name = name;
    v.pvehicle = Find("pvehicle", name.c_str());
    if (!v.pvehicle) return false;
    v.engine       = Linked(v.pvehicle, "engine");
    v.tires        = Linked(v.pvehicle, "tires");
    v.transmission = Linked(v.pvehicle, "transmission");
    v.damage       = Linked(v.pvehicle, "damagespecs");
    return true;
}

/* Acceleration is shown as peak engine torque; changes scale the whole curve. */
bool GetAccel(Vehicle &v, float &out) {
    float peak = 0.0f; bool any = false;
    for (int i = 0; i < kTorqueCurvePoints; ++i) {
        if (float *t = FloatAttr(v.engine, "TORQUE", i)) { peak = std::fmax(peak, *t); any = true; }
    }
    out = peak;
    return any && peak > 0.0f;
}
bool SetAccel(Vehicle &v, float value) {
    float peak;
    if (!GetAccel(v, peak)) return false;
    float scale = value / peak;
    for (int i = 0; i < kTorqueCurvePoints; ++i)
        if (float *t = FloatAttr(v.engine, "TORQUE", i)) *t *= scale;
    return true;
}

/* Grip is shown as the average of static grip (front+rear); changes shift all
 * static and dynamic grip values by the same amount. */
bool GetGrip(Vehicle &v, float &out) {
    AxlePair *s = AxleAttr(v.tires, "STATIC_GRIP");
    if (!s) return false;
    out = (s->front + s->rear) * 0.5f;
    return true;
}
bool SetGrip(Vehicle &v, float value) {
    float cur;
    if (!GetGrip(v, cur)) return false;
    float d = value - cur;
    for (const char *attr : {"STATIC_GRIP", "DYNAMIC_GRIP"})
        if (AxlePair *a = AxleAttr(v.tires, attr)) { a->front += d; a->rear += d; }
    return true;
}

bool GetScalar(nfsmw_Collection *c, const char *attr, float &out) {
    float *p = FloatAttr(c, attr);
    if (!p) return false;
    out = *p;
    return true;
}
bool SetScalar(nfsmw_Collection *c, const char *attr, float value) {
    float *p = FloatAttr(c, attr);
    if (!p) return false;
    *p = value;
    return true;
}

struct Stat {
    const char *command;
    const char *label;
    bool (*get)(Vehicle &, float &);
    bool (*set)(Vehicle &, float);
};

const Stat kStats[] = {
    {"mass",  "Mass",
        [](Vehicle &v, float &o) { return GetScalar(v.pvehicle, "MASS", o); },
        [](Vehicle &v, float x)  { return SetScalar(v.pvehicle, "MASS", x); }},
    {"accel", "Acceleration (peak torque)", GetAccel, SetAccel},
    {"grip",  "Grip", GetGrip, SetGrip},
    {"turn",  "Turn radius (steering)",
        [](Vehicle &v, float &o) { return GetScalar(v.tires, "STEERING", o); },
        [](Vehicle &v, float x)  { return SetScalar(v.tires, "STEERING", x); }},
    {"gear",  "Final gear ratio",
        [](Vehicle &v, float &o) { return GetScalar(v.transmission, "FINAL_GEAR", o); },
        [](Vehicle &v, float x)  { return SetScalar(v.transmission, "FINAL_GEAR", x); }},
};

/* ---- Police ---- */

const char *const kCopVehicles[] = {
    "copmidsize", "copsport", "copsporthench", "copsuv", "copsuvl",
    "copsuvpatrol", "copcross", "copgto", "copghost", "copsportghost",
    "copgtoghost", "cop1", "copheli",
};

std::vector<Vehicle> g_cops;

/* ---- Console I/O ---- */

Vehicle g_player;
bool g_havePlayer = false;
std::string g_carOverride;

std::string ReadLine(const char *prompt) {
    std::printf("%s", prompt);
    std::fflush(stdout);
    char buf[256];
    if (!std::fgets(buf, sizeof buf, stdin)) return "\x04"; /* EOF */
    std::string s(buf);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    size_t b = s.find_first_not_of(' ');
    return b == std::string::npos ? "" : s.substr(b);
}

std::string Lower(std::string s) {
    for (char &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

bool ParseNumber(const std::string &s, float &out) {
    char *end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || *end != '\0' || !std::isfinite(v)) return false;
    out = (float)v;
    return true;
}

void PrintStats(Vehicle &v) {
    for (const Stat &s : kStats) {
        float val;
        if (s.get(v, val)) std::printf("  %-6s %s: %.3f\n", s.command, s.label, val);
        else               std::printf("  %-6s %s: not found\n", s.command, s.label);
    }
}

void Scan() {
    std::string name = g_carOverride;
    if (name.empty()) {
        const char *skip = *NFSMW_PTR_AT(NFSMW_GLOBAL_SkipFEPlayerCar, const char *);
        if (Readable(skip, 1) && *skip) name = skip;
    }
    if (name.empty()) {
        std::printf("Scan: no vehicle name known. Use: car <name>  (e.g. car bmwm3gtre46)\n");
        return;
    }
    if (!LoadVehicle(name, g_player)) {
        g_havePlayer = false;
        std::printf("Scan: vehicle '%s' not found (vault not loaded yet?)\n", name.c_str());
        return;
    }
    g_havePlayer = true;
    std::printf("Scan: vehicle found (%s)\n", name.c_str());
    PrintStats(g_player);
}

void ApplyChange(const Stat &stat, const std::string &deltaText) {
    if (!g_havePlayer) { std::printf("Run 'scan' first.\n"); return; }
    float delta;
    if (!ParseNumber(deltaText, delta)) { std::printf("'%s' is not a number.\n", deltaText.c_str()); return; }
    float before;
    if (!stat.get(g_player, before)) { std::printf("%s not available on this vehicle.\n", stat.label); return; }
    if (!stat.set(g_player, before + delta)) { std::printf("Failed to write %s.\n", stat.label); return; }
    float after = before;
    stat.get(g_player, after);
    std::printf("Updated %s: %.3f - %.3f\n", stat.command, before, after);
}

void ScanPolice() {
    g_cops.clear();
    for (const char *name : kCopVehicles) {
        Vehicle v;
        if (LoadVehicle(name, v)) g_cops.push_back(v);
    }
    if (g_cops.empty()) { std::printf("Police scan: no police vehicles found.\n"); return; }
    std::printf("Police scan: %zu vehicles found\n", g_cops.size());
    for (Vehicle &c : g_cops) {
        float m = 0, h = 0;
        bool hm = GetScalar(c.pvehicle, "MASS", m);
        bool hh = GetScalar(c.damage, "HIT_POINTS", h);
        std::printf("  %-14s Mass: ", c.name.c_str());
        hm ? std::printf("%.1f", m) : std::printf("n/a");
        std::printf("   Health: ");
        hh ? std::printf("%.1f\n", h) : std::printf("n/a\n");
    }
}

void ApplyPoliceChange(bool health, const std::string &deltaText) {
    if (g_cops.empty()) { std::printf("Run 'police' first.\n"); return; }
    float delta;
    if (!ParseNumber(deltaText, delta)) { std::printf("'%s' is not a number.\n", deltaText.c_str()); return; }
    std::vector<float *> done; /* damagespecs can be shared between cars */
    for (Vehicle &c : g_cops) {
        float *p = health ? FloatAttr(c.damage, "HIT_POINTS") : FloatAttr(c.pvehicle, "MASS");
        if (!p) continue;
        bool seen = false;
        for (float *d : done) seen |= (d == p);
        if (seen) continue;
        done.push_back(p);
        float before = *p;
        *p = before + delta;
        std::printf("Updated %s %s: %.1f - %.1f\n", c.name.c_str(),
                    health ? "health" : "mass", before, *p);
    }
}

void Help() {
    std::printf(
        "Commands:\n"
        "  scan                  find the player vehicle and list stats\n"
        "  car <name>            set vehicle name manually, then 'scan'\n"
        "  mass|accel|grip|turn|gear [amount]   change a stat (prompts if no amount)\n"
        "  police                scan police vehicles\n"
        "  copmass|cophealth [amount]           change police mass / health\n"
        "  help, exit            (exit just stops reading input; game keeps running)\n");
}

void OpenConsole() {
    AllocConsole();
    SetConsoleTitleA("NFSMW Stat Console");
    FILE *f;
    freopen_s(&f, "CONOUT$", "w", stdout);
    freopen_s(&f, "CONOUT$", "w", stderr);
    freopen_s(&f, "CONIN$", "r", stdin);
}

} // namespace

NFSMW_PLUGIN_MAIN() {
    OpenConsole();
    std::printf("NFSMW Stat Console 1.0.0 - type 'help'\n");

    for (;;) {
        std::string line = ReadLine("> ");
        if (line == "\x04" || Lower(line) == "exit") break;
        if (line.empty()) continue;

        size_t sp = line.find(' ');
        std::string cmd = Lower(line.substr(0, sp));
        std::string arg = sp == std::string::npos ? "" : line.substr(line.find_first_not_of(' ', sp));

        if (cmd == "help" || cmd == "?") { Help(); continue; }
        if (cmd == "scan")   { Scan(); continue; }
        if (cmd == "police") { ScanPolice(); continue; }
        if (cmd == "car")    { g_carOverride = Lower(arg); Scan(); continue; }

        if (cmd == "copmass" || cmd == "cophealth") {
            if (g_cops.empty()) { std::printf("Run 'police' first.\n"); continue; }
            if (arg.empty()) arg = ReadLine("Change: ");
            ApplyPoliceChange(cmd == "cophealth", arg);
            continue;
        }

        bool handled = false;
        for (const Stat &s : kStats) {
            if (cmd != s.command) continue;
            handled = true;
            if (!g_havePlayer) { std::printf("Run 'scan' first.\n"); break; }
            if (arg.empty()) arg = ReadLine("Change: ");
            ApplyChange(s, arg);
            break;
        }
        if (!handled) std::printf("Unknown command '%s'. Type 'help'.\n", cmd.c_str());
    }
    return NFSMW_OK;
}
