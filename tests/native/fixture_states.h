#pragma once
// 1.4.0: ChaoGarageGetModStates (mod_api.h) as one line of text, for the end-to-end tests: "none" (no export), "null" (the export
// answered NULL), "bad" (wrong size or version), else "finished=<0|1>;<folder>:<id>=<state>;..." in the table's order.
#include "mod_api.h"
#include <string>

inline std::string FixtureStatesText(HMODULE host) {
    auto get = host ? (ChaoGarageGetModStatesFn)GetProcAddress(host, CHAOGARAGE_GET_MOD_STATES_NAME) : nullptr;
    if (!get) return "none";
    const ChaoGarageModStatesV1* s = get();
    if (!s) return "null";
    if (s->size < sizeof(ChaoGarageModStatesV1) || s->version != CHAOGARAGE_MOD_STATES_V1) return "bad";
    std::string out = "finished=" + std::to_string((long)s->finished);
    for (uint32_t i = 0; i < s->count; ++i) {
        const ChaoGarageModStateV1& m = s->mods[i];
        std::string folder;
        for (const wchar_t* p = m.folder; p && *p; ++p) folder += (*p > 0 && *p < 128) ? (char)*p : '?';
        out += ";" + folder + ":" + (m.id ? m.id : "(null)") + "=" + std::to_string(m.state);
    }
    return out;
}
