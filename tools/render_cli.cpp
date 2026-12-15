// Prova offline del motore di MOLD: genera un loop di prova (cassa, hat, basso in levare, clap, break),
// lo manda nel sidechain e scrive tre file WAV: il loop, MOLD da solo, loop + MOLD.
// Uso: render_cli <cartella> <nome> <matA> <matB> <form 0|1> <space 0|1> <hunger> [blend] [seconds] [loopGain]
#include "../Source/MoldEngine.h"
#include <cstdio>
#include <cstdlib>
#include <string>

static void writeWav (const std::string& path, const std::vector<float>& l, const std::vector<float>& r, int sr)
{
    FILE* f = std::fopen (path.c_str(), "wb");
    if (f == nullptr) return;
    const uint32_t n = (uint32_t) l.size(), bytes = n * 4;
    auto u32 = [f] (uint32_t v) { std::fwrite (&v, 4, 1, f); };
    auto u16 = [f] (uint16_t v) { std::fwrite (&v, 2, 1, f); };
    std::fwrite ("RIFF", 1, 4, f); u32 (36 + bytes); std::fwrite ("WAVEfmt ", 1, 8, f); u32 (16); u16 (1); u16 (2);
    u32 ((uint32_t) sr); u32 ((uint32_t) sr * 4); u16 (4); u16 (16); std::fwrite ("data", 1, 4, f); u32 (bytes);
    for (uint32_t i = 0; i < n; ++i)
    {
        const int16_t a = (int16_t) std::lround (std::max (-1.0f, std::min (1.0f, l[i])) * 32767.0f);
        const int16_t b = (int16_t) std::lround (std::max (-1.0f, std::min (1.0f, r[i])) * 32767.0f);
        std::fwrite (&a, 2, 1, f); std::fwrite (&b, 2, 1, f);
    }
    std::fclose (f);
}

struct Loop
{
    int sr; double bpm; mold::Rng rng;
    std::vector<float> make (double seconds, double gain, std::vector<double>* kicks)
    {
        const int n = (int) (seconds * sr);
        std::vector<float> x ((size_t) n, 0.0f);
        const double beatS = 60.0 / bpm;
        const int beats = (int) (seconds / beatS);
        for (int b = 0; b < beats; ++b)
        {
            const int bar = b / 4, inBar = b % 4;
            const bool brk = (bar % 8) == 6 || (bar % 8) == 7;   // break: restano solo gli hat
            const int t0 = (int) (b * beatS * sr);
            if (! brk)
            {
                if (kicks != nullptr) kicks->push_back (b * beatS);
                double ph = 0;
                for (int i = 0; i < (int) (0.30 * sr) && t0 + i < n; ++i)   // cassa: sweep + coda distorta
                {
                    const double t = (double) i / sr;
                    ph += (48.0 + 190.0 * std::exp (-t / 0.022)) / sr;
                    const double env = std::exp (-t / 0.11);
                    x[(size_t) (t0 + i)] += (float) (std::tanh (3.0 * std::sin (2 * mold::kPi * ph) * env) * 0.85 + (i < 90 ? rng.bi() * 0.5 * (1.0 - i / 90.0) : 0.0));
                }
                const int tb = t0 + (int) (0.5 * beatS * sr);            // basso in levare
                double pb = 0;
                for (int i = 0; i < (int) (0.16 * sr) && tb + i < n; ++i)
                {
                    const double t = (double) i / sr; pb += 87.3 / sr;
                    x[(size_t) (tb + i)] += (float) (std::tanh (2.0 * std::sin (2 * mold::kPi * pb)) * 0.4 * std::min (1.0, t / 0.004) * std::exp (-t / 0.09));
                }
                if (inBar == 1 || inBar == 3)                            // clap
                    for (int i = 0; i < (int) (0.12 * sr) && t0 + i < n; ++i)
                        x[(size_t) (t0 + i)] += rng.bi() * 0.35f * (float) std::exp (-(double) i / sr / 0.035);
            }
            const int th = t0 + (int) (0.5 * beatS * sr);                // hat in levare
            float hp = 0, last = 0;
            for (int i = 0; i < (int) (0.05 * sr) && th + i < n; ++i)
            {
                const float w = rng.bi(); hp = 0.9f * (hp + w - last); last = w;
                x[(size_t) (th + i)] += hp * 0.22f * (float) std::exp (-(double) i / sr / 0.012);
            }
        }
        for (auto& s : x) s *= (float) gain;
        return x;
    }
};

static double rms (const std::vector<float>& l, const std::vector<float>& r, double t0, double t1, int sr)
{
    const size_t a = (size_t) std::max (0.0, t0 * sr), b = std::min (l.size(), (size_t) (t1 * sr));
    if (b <= a) return 0.0;
    double s = 0; for (size_t i = a; i < b; ++i) s += 0.5 * ((double) l[i] * l[i] + (double) r[i] * r[i]);
    return std::sqrt (s / (double) (b - a));
}
static double db (double x) { return 20.0 * std::log10 (x + 1.0e-9); }

int main (int argc, char** argv)
{
    if (argc < 8) { std::printf ("uso: render_cli <cartella> <nome> <matA> <matB> <form> <space> <hunger> [blend] [seconds] [loopGain]\n"); return 2; }
    const std::string dir = argv[1], name = argv[2];
    const int sr = 48000; const double bpm = 150.0;
    mold::Params p;
    p.mat[0] = std::atoi (argv[3]); p.mat[1] = std::atoi (argv[4]);
    p.form = std::atoi (argv[5]); p.space = std::atoi (argv[6]); p.hunger = std::atof (argv[7]);
    p.blend = argc > 8 ? std::atof (argv[8]) : 0.5;
    const double seconds = argc > 9 ? std::atof (argv[9]) : 25.6;      // 16 battute a 150 BPM
    const double loopGain = argc > 10 ? std::atof (argv[10]) : 0.8;
    if (const char* e = std::getenv ("MOLD_MEMORY")) p.memory = std::atof (e);
    if (const char* e = std::getenv ("MOLD_CORRODE")) p.corrode = std::atof (e);
    if (const char* e = std::getenv ("MOLD_RATE")) p.rate = std::atoi (e);
    if (const char* e = std::getenv ("MOLD_GROWTH")) p.growth = std::atof (e);
    if (const char* e = std::getenv ("MOLD_RETREAT")) p.retreat = std::atof (e);
    if (const char* e = std::getenv ("MOLD_SPORE")) p.spore = std::atof (e);
    if (const char* e = std::getenv ("MOLD_ECHO")) p.echo = std::atof (e);
    if (const char* e = std::getenv ("MOLD_COLONY")) p.colony = std::atoi (e);
    if (const char* e = std::getenv ("MOLD_GENESEED")) { mold::Rng g; g.s = (uint32_t) std::atoi (e) * 2654435761u + 1u; for (int s = 0; s < 2; ++s) for (int k = 0; k < mold::kGenes; ++k) p.gene[s][k] = g.uni(); }
    const bool trace = std::getenv ("MOLD_TRACE") != nullptr;

    Loop lp { sr, bpm, {} };
    std::vector<double> kicks;
    const auto loop = lp.make (seconds, loopGain, &kicks);
    const int n = (int) loop.size();

    mold::Engine eng; eng.prepare (sr); eng.setParams (p);
    std::vector<float> L ((size_t) n), R ((size_t) n);
    // accordi: Fm9, Fm9, Dbmaj9, Eb9, uno ogni 2 battute
    static const int chords[4][5] = { { 53, 56, 60, 63, 67 }, { 53, 56, 60, 63, 67 }, { 49, 53, 56, 60, 63 }, { 51, 55, 58, 61, 65 } };
    const int block = 256; int cur = -1; double peak = 0; int maxVoices = 0;
    const char* dumpPath = std::getenv ("MOLD_DUMP");
    std::string dump = "window.MOLD_PREVIEW={fps:30,bands:" + std::to_string (mold::kBands) + ",frames:[";
    float hLv[mold::kBands], hCol[mold::kBands], hAct[mold::kBands]; int nextFrame = 0, frames = 0;
    auto resetHold = [&] { for (int b = 0; b < mold::kBands; ++b) { hLv[b] = 0; hCol[b] = 2; hAct[b] = 0; } };
    resetHold();
    for (int pos = 0; pos < n; pos += block)
    {
        const int m = std::min (block, n - pos);
        const double beat = pos / (double) sr * bpm / 60.0;
        const int ch = ((int) (beat / 8.0)) % 4;
        if (ch != cur) { eng.allNotesOff(); for (int k : chords[ch]) eng.noteOn (k, 0.8); cur = ch; }
        eng.setTransport (true, beat, bpm);
        eng.render (L.data() + pos, R.data() + pos, loop.data() + pos, loop.data() + pos, m);
        maxVoices = std::max (maxVoices, eng.activeVoices());
        if (dumpPath != nullptr)
        {
            for (int b = 0; b < mold::kBands; ++b) { hLv[b] = std::max (hLv[b], eng.bandLevel (b)); hCol[b] = std::min (hCol[b], eng.bandCol (b)); hAct[b] = std::max (hAct[b], eng.bandAct (b)); }
            if (pos + m >= nextFrame)
            {
                auto row = [&] (const float* x) { std::string s = "["; for (int b = 0; b < mold::kBands; ++b) { char t2[16]; std::snprintf (t2, sizeof (t2), "%s%.2f", b ? "," : "", x[b]); s += t2; } return s + "]"; };
                float mm[mold::kBands]; for (int b = 0; b < mold::kBands; ++b) mm[b] = eng.bandMem (b);
                dump += (frames++ ? "," : "") + std::string ("[") + row (hLv) + "," + row (hCol) + "," + row (hAct) + "," + row (mm) + "]";
                resetHold(); nextFrame += sr / 30;
            }
        }
        if (trace && pos > 4 * sr && pos < 4 * sr + (int) (0.8 * sr) && (pos / block) % 4 == 0)
        {
            std::printf ("%6.3f ", pos / (double) sr - 4.0);
            for (int b = 0; b < mold::kBands; ++b) std::printf ("%c", eng.bandInRange (b) ? (eng.bandCol (b) > 0.5f ? '#' : (eng.bandLevel (b) > 0.45f ? '.' : ' ')) : '|');
            std::printf ("  v=%d\n", eng.activeVoices());
        }
    }
    for (int i = 0; i < n; ++i) { peak = std::max (peak, (double) std::max (std::fabs (L[(size_t) i]), std::fabs (R[(size_t) i]))); if (! std::isfinite (L[(size_t) i]) || ! std::isfinite (R[(size_t) i])) { std::printf ("NaN!\n"); return 1; } }

    // misure: MOLD sopra la cassa (primi 50 ms), tra una cassa e l'altra, nel break
    double onKick = 0, gap = 0; int c = 0;
    for (double k : kicks) if (k > 2.0) { onKick += rms (L, R, k + 0.004, k + 0.06, sr); gap += rms (L, R, k + 0.32, k + 0.395, sr); ++c; }
    onKick /= std::max (1, c); gap /= std::max (1, c);
    const double barS = 4 * 60.0 / bpm;
    const double brk = rms (L, R, 6 * barS + 0.5, 8 * barS, sr), full = rms (L, R, 2 * barS, 6 * barS, sr);
    std::printf ("%-22s picco %5.1f dB | sulla cassa %6.1f dB | tra le casse %6.1f dB | pieno %6.1f dB | break %6.1f dB | voci max %d\n",
                 name.c_str(), db (peak), db (onKick), db (gap), db (full), db (brk), maxVoices);

    if (dumpPath != nullptr) { dump += "]};\n"; if (FILE* f = std::fopen (dumpPath, "wb")) { std::fwrite (dump.data(), 1, dump.size(), f); std::fclose (f); } std::printf ("mappa: %d fotogrammi in %s\n", frames, dumpPath); }
    std::vector<float> ml ((size_t) n), mr ((size_t) n);
    for (int i = 0; i < n; ++i) { ml[(size_t) i] = 0.7f * (loop[(size_t) i] + L[(size_t) i]); mr[(size_t) i] = 0.7f * (loop[(size_t) i] + R[(size_t) i]); }
    writeWav (dir + "/" + name + " - MOLD solo.wav", L, R, sr);
    writeWav (dir + "/" + name + " - mix.wav", ml, mr, sr);
    return 0;
}
