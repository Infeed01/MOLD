// Ogni preset di fabbrica passa dal motore con un sidechain adatto alla sua categoria: deve suonare e restare nei limiti.
#include "../Source/ParamMap.h"
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

int main (int argc, char** argv)
{
    std::ifstream in (argc > 1 ? argv[1] : "presets/factory.txt");
    if (! in) { std::printf ("factory.txt non trovato\n"); return 2; }
    std::string line; int fails = 0, count = 0;
    while (std::getline (in, line))
    {
        const auto a = line.find ('|'), b = line.find ('|', a + 1);
        if (a == std::string::npos || b == std::string::npos) continue;
        const std::string cat = line.substr (0, a), name = line.substr (a + 1, b - a - 1);
        float v[pid::count]; for (int i = 0; i < pid::count; ++i) v[i] = pid::defaults[i];
        std::istringstream ss (line.substr (b + 1)); std::string tok; bool unknown = false;
        while (ss >> tok)
        {
            const auto e = tok.find ('='); bool found = false;
            for (int i = 0; i < pid::count; ++i) if (tok.substr (0, e) == pid::names[i]) { v[i] = std::stof (tok.substr (e + 1)); found = true; }
            if (! found) { unknown = true; std::printf ("  parametro sconosciuto: %s\n", tok.c_str()); }
        }
        const double sr = 48000.0; const int n = (int) (8.0 * sr);
        mold::Engine e; e.prepare (sr); e.setParams (paramsFromValues (v));
        std::vector<float> L ((size_t) n), R ((size_t) n), sc ((size_t) n, 0.0f);
        mold::Rng rng;
        const bool full = cat == "FULL MIX", brk = cat == "BREAK";
        for (int i = 0; i < n; ++i)
        {
            const double t = std::fmod (i / sr, 0.4);
            double g = 0.0;
            if (! brk) g = full ? (t < 0.25 ? 0.5 * std::exp (-t / 0.12) + 0.02 : 0.02) : (t < 0.1 ? 0.5 * std::exp (-t / 0.04) : 0.0);
            sc[(size_t) i] = (float) (rng.bi() * g);
        }
        for (int k : { 53, 56, 60, 63, 67 }) e.noteOn (k, 0.8);
        for (int pos = 0; pos < n; pos += 256)
        {
            e.setTransport (true, pos / sr * 2.5, 150.0);
            e.render (L.data() + pos, R.data() + pos, brk ? nullptr : sc.data() + pos, brk ? nullptr : sc.data() + pos, std::min (256, n - pos));
        }
        double s = 0, pk = 0; bool fin = true;
        for (int i = (int) (2 * sr); i < n; ++i) { s += 0.5 * ((double) L[(size_t) i] * L[(size_t) i] + (double) R[(size_t) i] * R[(size_t) i]); pk = std::max (pk, (double) std::fabs (L[(size_t) i])); if (! std::isfinite (L[(size_t) i]) || ! std::isfinite (R[(size_t) i])) fin = false; }
        const double db = 10.0 * std::log10 (s / (6 * sr) + 1e-12);
        const bool ok = fin && ! unknown && db > -40.0 && db < -11.0 && pk <= 1.0;
        std::printf ("%s  %-9s %-20s %6.1f dB RMS, picco %.2f\n", ok ? "ok  " : "FAIL", cat.c_str(), name.c_str(), db, pk);
        if (! ok) ++fails;
        ++count;
    }
    std::printf ("\n%d preset, %d falliti\n", count, fails);
    return fails == 0 && count == 30 ? 0 : 1;
}
