#pragma once
#include "MoldEngine.h"

// Elenco dei parametri: l'ordine qui e l'ordine dei valori passati al motore.
namespace pid
{
enum
{
    hunger = 0, growth, retreat, space, freeze, memory, form, rate, rangeLo, rangeHi,
    matA, matB, blend, decayA, brightA, dirtA, decayB, brightB, dirtB, spread,
    spore, sporeSize, echo, echoTime, echoFb, corrode, corrodeLink, output,
    count
};
static const char* const names[count] =
{
    "hunger", "growth", "retreat", "space", "freeze", "memory", "form", "rate", "rangeLo", "rangeHi",
    "matA", "matB", "blend", "decayA", "brightA", "dirtA", "decayB", "brightB", "dirtB", "spread",
    "spore", "sporeSize", "echo", "echoTime", "echoFb", "corrode", "corrodeLink", "output"
};
}

inline mold::Params paramsFromValues (const float* v)
{
    mold::Params p;
    p.hunger = v[pid::hunger];
    p.growth = v[pid::growth] * 0.001;      // il parametro e in millisecondi
    p.retreat = v[pid::retreat] * 0.001;
    p.space = (int) std::lround (v[pid::space]);
    p.freeze = v[pid::freeze] > 0.5f;
    p.memory = v[pid::memory];
    p.form = (int) std::lround (v[pid::form]);
    p.rate = (int) std::lround (v[pid::rate]);
    p.rangeLo = v[pid::rangeLo];
    p.rangeHi = v[pid::rangeHi];
    p.mat[0] = (int) std::lround (v[pid::matA]);
    p.mat[1] = (int) std::lround (v[pid::matB]);
    p.blend = v[pid::blend];
    p.decay[0] = v[pid::decayA]; p.bright[0] = v[pid::brightA]; p.dirt[0] = v[pid::dirtA];
    p.decay[1] = v[pid::decayB]; p.bright[1] = v[pid::brightB]; p.dirt[1] = v[pid::dirtB];
    p.spread = v[pid::spread];
    p.spore = v[pid::spore]; p.sporeSize = v[pid::sporeSize];
    p.echo = v[pid::echo]; p.echoTime = (int) std::lround (v[pid::echoTime]); p.echoFb = v[pid::echoFb];
    p.corrode = v[pid::corrode]; p.corrodeLink = v[pid::corrodeLink] > 0.5f;
    p.outGain = std::pow (10.0, v[pid::output] / 20.0);
    return p;
}
