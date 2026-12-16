// Test automatici del motore di MOLD (senza JUCE). Esce con 0 se passano tutti.
#include "../Source/MoldEngine.h"
#include <algorithm>
#include <cstdio>

static int fails = 0;
static void check (bool ok, const char* what, double value = 0.0)
{
    std::printf ("%s  %-58s %9.2f\n", ok ? "ok  " : "FAIL", what, value);
    if (! ok) ++fails;
}
static double db (double x) { return 20.0 * std::log10 (x + 1.0e-12); }

struct Run { std::vector<float> l, r; bool finite = true; double peak = 0; };

// sc: 0 = nessun sidechain, 1 = rumore continuo forte, 2 = rumore a colpi (120 ms ogni 400 ms), 3 = silenzio poi rumore dopo 2 s,
//     4 = cassa hardtechno distorta a 170 BPM con coda lunga, 5 = mix pieno a 170 BPM (cassa, rumble, accordo che pompa), 6 = rumore fermo
static double scGain = 1.0;
static Run run (mold::Params p, double seconds, int sc, double sr = 48000.0, int block = 256, const std::vector<int>& chord = { 53, 56, 60, 63, 67 })
{
    mold::Engine e; e.prepare (sr); e.setParams (p);
    const int n = (int) (seconds * sr);
    Run out; out.l.assign ((size_t) n, 0.0f); out.r.assign ((size_t) n, 0.0f);
    std::vector<float> s ((size_t) n, 0.0f);
    mold::Rng rng;
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        float g = 0.0f;
        if (sc == 1) g = 0.5f;
        else if (sc == 2) g = std::fmod (t, 0.4) < 0.12 ? 0.5f : 0.0f;
        else if (sc == 3) g = t > 2.0 ? 0.5f : 0.0f;
        s[(size_t) i] = rng.bi() * g;
        if (sc == 6) s[(size_t) i] = rng.bi() * 0.4f;
        if (sc == 4 || sc == 5)
        {
            const double beat = 60.0 / 170.0, tb = std::fmod (t, beat);
            const double ph = 45.0 * tb + 260.0 * 0.018 * (1.0 - std::exp (-tb / 0.018));       // sweep della cassa
            double k = std::tanh (6.0 * std::sin (2.0 * mold::kPi * ph) * std::exp (-tb / 0.16)) * (tb < 0.34 ? 1.0 : 0.0);
            k += rng.bi() * 0.5 * std::exp (-tb / 0.004);
            double x = 0.85 * k;
            if (sc == 5)
            {
                if (tb > 0.06) x += 0.5 * std::tanh (3.0 * std::sin (2.0 * mold::kPi * 43.6 * (tb - 0.06))) * std::exp (-(tb - 0.06) / 0.12);
                double saw = 0.0; for (double f : { 174.6, 207.7, 261.6, 349.2 }) saw += 0.12 * 2.0 * (std::fmod (t * f, 1.0) - 0.5);
                x += saw * std::min (1.0, tb / beat * 2.2) + rng.bi() * 0.01;
                x = std::tanh (1.8 * x) * 0.75;
            }
            s[(size_t) i] = (float) x;
        }
        s[(size_t) i] *= (float) scGain;
    }
    for (int k : chord) e.noteOn (k, 0.8);
    for (int pos = 0; pos < n; pos += block)
    {
        const int m = std::min (block, n - pos);
        e.setTransport (true, pos / sr * 150.0 / 60.0, 150.0);
        e.render (out.l.data() + pos, out.r.data() + pos, sc == 0 ? nullptr : s.data() + pos, sc == 0 ? nullptr : s.data() + pos, m);
    }
    for (int i = 0; i < n; ++i)
    {
        if (! std::isfinite (out.l[(size_t) i]) || ! std::isfinite (out.r[(size_t) i])) out.finite = false;
        out.peak = std::max (out.peak, (double) std::max (std::fabs (out.l[(size_t) i]), std::fabs (out.r[(size_t) i])));
    }
    return out;
}
static double rms (const Run& r, double t0, double t1, double sr = 48000.0)
{
    const size_t a = (size_t) (t0 * sr), b = std::min (r.l.size(), (size_t) (t1 * sr));
    double s = 0; for (size_t i = a; i < b; ++i) s += 0.5 * ((double) r.l[i] * r.l[i] + (double) r.r[i] * r.r[i]);
    return std::sqrt (s / std::max<size_t> (1, b - a));
}

int main()
{
    static const char* names[5] = { "METAL", "ORGANIC", "GLASS", "SCREECH", "HOWL" };
    char buf[128];

    // 1. senza note non suona
    { mold::Params p; auto r = run (p, 1.0, 0, 48000.0, 256, {}); check (r.peak < 1.0e-6, "senza note: silenzio", db (r.peak)); }

    // 2. ogni materiale, in tutte e due le forme, suona senza sidechain e resta sotto il limite
    for (int form = 0; form < 2; ++form)
        for (int m = 0; m < 5; ++m)
        {
            mold::Params p; p.mat[0] = p.mat[1] = m; p.form = form; p.spore = 0.0; p.echo = 0.0;
            auto r = run (p, 4.0, 0);
            const double lv = db (rms (r, 0.5, 4.0));
            std::snprintf (buf, sizeof (buf), "%s %s: suona (dB RMS)", form == 0 ? "SWARM" : "VOICES", names[m]);
            check (r.finite && lv > -40.0 && lv < -8.0 && r.peak <= 1.21, buf, lv);
            double dc = 0; for (float x : r.l) dc += x; dc /= (double) r.l.size();
            std::snprintf (buf, sizeof (buf), "%s %s: niente continua", form == 0 ? "SWARM" : "VOICES", names[m]);
            check (std::fabs (dc) < 0.003, buf, dc * 1000.0);
        }

    // 3. mix pieno (ABS): la muffa tace
    for (int m = 0; m < 5; ++m)
    {
        mold::Params p; p.mat[0] = p.mat[1] = m; p.space = mold::Abs; p.spore = 0.3; p.echo = 0.3;
        auto r = run (p, 3.0, 1);
        std::snprintf (buf, sizeof (buf), "%s: mix pieno in ABS, tace (dB)", names[m]);
        check (db (rms (r, 1.0, 3.0)) < -70.0, buf, db (rms (r, 1.0, 3.0)));
    }

    // 4. mix a colpi: suona nei buchi e si scansa dai colpi (anche le code degli effetti)
    for (int space = 0; space < 2; ++space)
    {
        mold::Params p; p.mat[0] = mold::Howl; p.mat[1] = mold::Metal; p.space = space; p.growth = 0.05; p.hunger = 0.6; p.spore = 0.4; p.echo = 0.3;
        auto r = run (p, 8.0, 2);
        double on = 0, off = 0; int c = 0;
        for (double t = 2.0; t < 7.5; t += 0.4) { on += rms (r, t + 0.03, t + 0.12); off += rms (r, t + 0.25, t + 0.39); ++c; }
        std::snprintf (buf, sizeof (buf), "%s: nei buchi piu forte che sui colpi (dB di differenza)", space == 0 ? "ABS" : "REL");
        check (db (off / c) - db (on / c) > 12.0, buf, db (off / c) - db (on / c));
        std::snprintf (buf, sizeof (buf), "%s: nei buchi si sente (dB)", space == 0 ? "ABS" : "REL");
        check (db (off / c) > -45.0, buf, db (off / c));
    }

    // 5. FREEZE: la mappa congelata resta anche quando il mix si riempie
    {
        mold::Params p; p.space = mold::Abs; p.freeze = true; p.spore = 0; p.echo = 0;
        auto r = run (p, 5.0, 3);
        check (db (rms (r, 3.0, 5.0)) > -40.0, "FREEZE: continua a suonare sul mix pieno (dB)", db (rms (r, 3.0, 5.0)));
        p.freeze = false;
        auto r2 = run (p, 5.0, 3);
        check (db (rms (r2, 3.0, 5.0)) < -70.0, "senza FREEZE: sul mix pieno tace (dB)", db (rms (r2, 3.0, 5.0)));
    }

    // 6. HUNGER: piu fame, piu suono, senza salti (su una cassa hardtechno vera e su un mix pieno)
    for (int space = 0; space < 2; ++space)
    {
        mold::Params p; p.spore = 0; p.echo = 0; p.space = space;
        const int sc = space == 0 ? 4 : 5;
        double prev = -200.0, lo = 0, hi = 0; bool rising = true, noCliff = true;
        for (double h : { 0.1, 0.3, 0.5, 0.7, 0.9 })
        {
            p.hunger = h; const double lv = db (rms (run (p, 6.0, sc), 1.5, 6.0));
            if (lv < prev - 0.5) rising = false;
            if (prev > -150.0 && lv - prev > 20.0) noCliff = false;
            if (h == 0.1) lo = lv; if (h == 0.9) hi = lv; prev = lv;
        }
        snprintf (buf, sizeof (buf), "%s: HUNGER da 0.1 a 0.9 sale sempre, senza salti (dB di differenza)", space == 0 ? "cassa 170 in ABS" : "mix pieno 170 in REL");
        check (rising && noCliff && hi > lo + 4.0, buf, hi - lo);
    }

    // 6b. i casi reali di Matteo: a meta HUNGER deve suonare, e scansarsi dalla cassa
    {
        auto kickWin = [] (const Run& r, double a, double b)
        {
            const double beat = 60.0 / 170.0; double s = 0; int c = 0;
            for (double t = 6 * beat; t + beat < 7.5; t += beat) { s += rms (r, t + a, t + b) * rms (r, t + a, t + b); ++c; }
            return 10.0 * std::log10 (s / c + 1e-12);
        };
        mold::Params p; p.spore = 0; p.echo = 0; p.hunger = 0.5;
        p.space = mold::Abs; auto k = run (p, 8.0, 4);
        check (db (rms (k, 1.5, 8.0)) > -36.0, "cassa 170 in ABS, HUNGER a meta: suona (dB)", db (rms (k, 1.5, 8.0)));
        check (kickWin (k, 0.24, 0.34) - kickWin (k, 0.015, 0.07) > 6.0, "cassa 170: tra le casse piu forte che sulla cassa (dB)", kickWin (k, 0.24, 0.34) - kickWin (k, 0.015, 0.07));
        p.form = mold::Swarm; p.colony = 1; p.rate = 1; auto k2 = run (p, 8.0, 4);
        check (db (rms (k2, 1.5, 8.0)) > -36.0, "cassa 170 in ABS, SWARM per nota a 1/8, HUNGER a meta: suona (dB)", db (rms (k2, 1.5, 8.0)));
        p = mold::Params(); p.spore = 0; p.echo = 0; p.hunger = 0.5; p.space = mold::Rel;
        auto f = run (p, 8.0, 5);
        check (db (rms (f, 1.5, 8.0)) > -36.0, "mix pieno 170 in REL, HUNGER a meta: suona (dB)", db (rms (f, 1.5, 8.0)));
        auto nz = run (p, 6.0, 6);
        check (db (rms (nz, 2.0, 6.0)) < -45.0, "rumore fermo in REL, HUNGER a meta: resta quasi zitto (dB)", db (rms (nz, 2.0, 6.0)));
        const double a = db (rms (f, 1.5, 8.0));
        scGain = 0.25; const double b = db (rms (run (p, 8.0, 5), 1.5, 8.0)); scGain = 1.0;
        check (std::fabs (a - b) < 2.0, "lo stesso mix 12 dB piu basso suona uguale (dB di differenza)", a - b);
    }

    // 7. intonazione: una nota sola (La 220 Hz), si misura il periodo con l'autocorrelazione
    for (int m : { (int) mold::Organic, (int) mold::Glass, (int) mold::Howl, (int) mold::Metal })
    {
        mold::Params p; p.mat[0] = p.mat[1] = m; p.rangeLo = 200.0; p.rangeHi = 245.0; p.spore = 0; p.echo = 0; p.spread = 0; p.hunger = 1.0; p.rate = 1;
        p.dirt[0] = p.dirt[1] = 0.1;
        auto r = run (p, 4.0, 0, 48000.0, 256, { 57 });
        const int N = 16384, off = 48000;
        double best = -1; int bestLag = 0;
        for (int lag = 150; lag <= 300; ++lag)
        {
            double s = 0; for (int i = 0; i < N; ++i) s += (double) r.l[(size_t) (off + i)] * r.l[(size_t) (off + i + lag)];
            if (s > best) { best = s; bestLag = lag; }
        }
        const double hz = 48000.0 / bestLag;
        std::snprintf (buf, sizeof (buf), "%s: intonato su 220 Hz (Hz misurati)", names[m]);
        check (std::fabs (hz - 220.0) < 5.0, buf, hz);
    }

    // 8. altre frequenze di campionamento e blocchi piccoli
    for (double sr : { 44100.0, 88200.0, 96000.0 })
    {
        mold::Params p; p.mat[0] = mold::Howl; p.mat[1] = mold::Screech; p.corrode = 0.6;
        auto r = run (p, 3.0, 2, sr, 64);
        std::snprintf (buf, sizeof (buf), "%.0f Hz: suona, niente NaN (dB)", sr);
        check (r.finite && r.peak <= 1.21 && db (rms (r, 0.5, 3.0, sr)) > -50.0, buf, db (rms (r, 0.5, 3.0, sr)));
    }
    {
        mold::Params p; p.mat[0] = mold::Metal; p.mat[1] = mold::Organic;
        auto a = run (p, 3.0, 2, 48000.0, 64), b = run (p, 3.0, 2, 48000.0, 1000);
        double diff = 0; for (size_t i = 0; i < a.l.size(); ++i) diff = std::max (diff, (double) std::fabs (a.l[i] - b.l[i]));
        check (diff < 1.0e-6, "stesso audio con blocchi da 64 e da 1000 campioni", diff);
    }

    // 9. valori estremi dei controlli
    {
        mold::Params p; p.hunger = 1; p.growth = 0.05; p.retreat = 0.001; p.memory = 1; p.blend = 1; p.corrode = 1; p.corrodeLink = true; p.spore = 1; p.sporeSize = 1; p.echo = 1; p.echoFb = 0.9;
        p.decay[0] = p.decay[1] = 1; p.bright[0] = p.bright[1] = 1; p.dirt[0] = p.dirt[1] = 1; p.rate = 5; p.rangeLo = 60; p.rangeHi = 15000; p.outGain = 2.0;
        bool ok = true; double pk = 0;
        for (int a = 0; a < 5; ++a) { p.mat[0] = a; p.mat[1] = 4 - a; for (int form = 0; form < 2; ++form) { p.form = form; auto r = run (p, 3.0, 2); ok = ok && r.finite && r.peak <= 1.21; pk = std::max (pk, r.peak); } }
        check (ok, "tutto al massimo: niente NaN, uscita protetta (picco)", pk);
    }

    // 10. una colonia per nota: suona, ed e piu densa della testa sola su un sidechain spoglio
    {
        mold::Params p; p.spore = 0; p.echo = 0; p.mat[0] = p.mat[1] = mold::Organic;
        const double one = db (rms (run (p, 6.0, 0), 1.0, 6.0));
        p.colony = 1; auto r = run (p, 6.0, 0);
        const double per = db (rms (r, 1.0, 6.0));
        check (r.finite && per > one + 0.5 && per < -8.0, "colonia per nota: piu densa della testa sola (dB di differenza)", per - one);
        p.form = mold::Swarm; auto r2 = run (p, 4.0, 2);
        check (r2.finite && db (rms (r2, 1.0, 4.0)) > -45.0, "colonia per nota in SWARM: suona (dB)", db (rms (r2, 1.0, 4.0)));
    }

    // 11. SEED: 300 materiali mutati a caso, nessuno esplode, tace o perde l'intonazione di troppo
    {
        mold::Rng g; g.s = 777u; bool ok = true; double lo = 0, hi = -200; int bad = 0;
        for (int k = 0; k < 300; ++k)
        {
            mold::Params p; p.spore = 0; p.echo = 0; p.mat[0] = p.mat[1] = k % 5; p.form = (k / 5) % 2; p.colony = (k / 10) % 2;
            for (int s = 0; s < 2; ++s) { for (int i = 0; i < mold::kGenes; ++i) p.gene[s][i] = g.uni(); p.decay[s] = g.uni(); p.bright[s] = g.uni(); p.dirt[s] = g.uni(); }
            auto r = run (p, 2.0, 0);
            const double lv = db (rms (r, 0.3, 2.0));
            lo = std::min (lo, lv); hi = std::max (hi, lv);
            if (! r.finite || r.peak > 1.21 || lv < -48.0 || lv > -6.0) { ok = false; ++bad; }
        }
        check (ok, "SEED: 300 materiali mutati, tutti suonano e restano nei limiti (falliti)", bad);
        std::printf ("      livelli dei materiali mutati: da %.1f a %.1f dB\n", lo, hi);
    }

    // 12. la frase: con MEMORY al massimo le due battute si ripetono uguali, con un altro seme cambiano, e la densita resta ferma
    {
        auto onsets = [] (mold::Params p, double seconds)
        {
            // istanti in cui nasce una nota (salto di livello in uscita), a risoluzione di 1/16 a 150 BPM
            mold::Engine e; e.prepare (48000.0); e.setParams (p);
            for (int k : { 53, 56, 60, 63, 67 }) e.noteOn (k, 0.8);
            const int n = (int) (seconds * 48000.0); std::vector<float> L ((size_t) n), R ((size_t) n);
            std::vector<int> born; int prevCount = 0;
            for (int pos = 0; pos < n; pos += 64)
            {
                e.setTransport (true, pos / 48000.0 * 2.5, 150.0);
                e.render (L.data() + pos, R.data() + pos, nullptr, nullptr, 64);
                const int c = e.activeVoices();
                if (c > prevCount) born.push_back ((int) std::lround (pos / 48000.0 * 2.5 * 4.0));   // in sedicesimi
                prevCount = c;
            }
            return born;
        };
        mold::Params p; p.memory = 1.0; p.spore = 0; p.echo = 0; p.mat[0] = p.mat[1] = mold::Organic; p.decay[0] = p.decay[1] = 0.1;
        auto a1 = onsets (p, 12.8);                      // 8 battute = 4 frasi
        std::vector<int> ph[4];
        for (int x : a1) if (x >= 0 && x < 128) ph[x / 32].push_back (x % 32);
        for (auto& v : ph) { std::sort (v.begin(), v.end()); v.erase (std::unique (v.begin(), v.end()), v.end()); }
        const bool same = ! ph[1].empty() && ph[1] == ph[2] && ph[2] == ph[3];
        check (same, "MEMORY al massimo: la frase di 2 battute si ripete uguale (passi nella frase)", (double) ph[2].size());
        p.patternSeed = 777u; auto b1 = onsets (p, 12.8);
        std::vector<int> pb; for (int x : b1) if (x >= 64 && x < 96) pb.push_back (x % 32);
        std::sort (pb.begin(), pb.end()); pb.erase (std::unique (pb.begin(), pb.end()), pb.end());
        check (pb != ph[2], "NEW PATTERN (altro seme): la frase cambia", (double) pb.size());
        p.patternSeed = 1u; p.memory = 0.0; auto c1 = onsets (p, 12.8);
        std::vector<int> pc[4]; for (int x : c1) if (x >= 0 && x < 128) pc[x / 32].push_back (x % 32);
        for (auto& v : pc) { std::sort (v.begin(), v.end()); v.erase (std::unique (v.begin(), v.end()), v.end()); }
        check (! (pc[1] == pc[2] && pc[2] == pc[3]), "MEMORY a zero: la frase non si ripete identica", 0.0);
    }

    // 13. sporco al massimo: i materiali restano intonati
    for (int m : { (int) mold::Organic, (int) mold::Glass, (int) mold::Howl, (int) mold::Metal })
    {
        mold::Params p; p.mat[0] = p.mat[1] = m; p.rangeLo = 200.0; p.rangeHi = 245.0; p.spore = 0; p.echo = 0; p.spread = 0; p.hunger = 1.0; p.rate = 1;
        p.dirt[0] = p.dirt[1] = 0.85;
        auto r = run (p, 4.0, 0, 48000.0, 256, { 57 });
        const int N = 16384, off = 48000;
        double best = -1; int bestLag = 0;
        for (int lag = 150; lag <= 300; ++lag)
        {
            double s2 = 0; for (int i = 0; i < N; ++i) s2 += (double) r.l[(size_t) (off + i)] * r.l[(size_t) (off + i + lag)];
            if (s2 > best) { best = s2; bestLag = lag; }
        }
        const double hz = 48000.0 / bestLag;
        snprintf (buf, sizeof (buf), "%s con DIRT 0.85: ancora intonato su 220 Hz (Hz misurati)", names[m]);
        check (std::fabs (hz - 220.0) < 6.0, buf, hz);
    }

    std::printf ("\n%s (%d falliti)\n", fails == 0 ? "TUTTI I TEST PASSATI" : "TEST FALLITI", fails);
    return fails == 0 ? 0 : 1;
}
