#pragma once
// MOLD - motore audio (senza JUCE).
// Lo strumento ascolta il mix dal sidechain e fa crescere il suono solo nelle bande e nei momenti rimasti liberi.
//   1. ANALISI: banco di 30 filtri passa-banda (60 Hz - 15 kHz) con inseguitori d'inviluppo, senza latenza
//   2. SPACE: ABS (silenzio vero) oppure REL (sotto il livello tipico della banda)
//   3. COLONIZZAZIONE: valore 0..1 per banda, sale piano (GROWTH), scende in fretta (RETREAT)
//   4. GENERAZIONE: SWARM (granuli sulle armoniche delle note) o VOICES (tre voci a tempo sulle note dell'accordo)
//   5. VITA: ogni nota muore se la sua banda si riempie mentre suona
//   6. EFFETTI: CORRODE, ECHO, SPORE; le code vivono solo nello spazio libero
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace mold
{
constexpr int kBands = 30;
constexpr int kMaxVoices = 24;
constexpr int kSteps = 16;        // posizioni nella battuta ricordate da MEMORY (sedicesimi)
constexpr int kCtl = 32;          // campioni tra due aggiornamenti di controllo
constexpr int kMaxNotes = 16;
constexpr int kHowlBuf = 8192;
constexpr int kGenes = 6;
constexpr int kPhrase = 64;       // passi massimi di una frase (2 battute a 1/32)
constexpr double kPi = 3.14159265358979323846;
constexpr double kLoHz = 60.0, kHiHz = 15000.0;

enum Material { Metal = 0, Organic, Glass, Screech, Howl, kNumMaterials };
enum Form { Swarm = 0, Voices };
enum Space { Abs = 0, Rel };

struct Params
{
    double hunger = 0.5;
    double growth = 0.09;     // secondi
    double retreat = 0.012;   // secondi
    int space = Rel;
    bool freeze = false;
    double memory = 0.0;
    int form = Voices;
    int rate = 3;             // 0: 1/4, 1: 1/8, 2: 1/8T, 3: 1/16, 4: 1/16T, 5: 1/32
    double rangeLo = 150.0, rangeHi = 6000.0;
    int mat[2] = { Howl, Screech };
    double blend = 0.5;
    double decay[2] = { 0.5, 0.5 }, bright[2] = { 0.5, 0.5 }, dirt[2] = { 0.3, 0.3 };
    double spread = 0.6;
    double spore = 0.25, sporeSize = 0.55;
    double echo = 0.15, echoFb = 0.45;
    int echoTime = 1;         // 0: 1/16, 1: 1/8, 2: 1/8D, 3: 1/4
    double corrode = 0.0;
    bool corrodeLink = false;
    double outGain = 1.0;
    uint32_t patternSeed = 1u;   // la frase: cambia con NEW PATTERN
    int colony = 0;           // 0: una testa sola con tre voci, 1: una colonia per ogni nota tenuta
    double gene[2][kGenes] = { { 0.5, 0.5, 0.5, 0.5, 0.5, 0.5 }, { 0.5, 0.5, 0.5, 0.5, 0.5, 0.5 } };   // l'interno dei materiali (0.5 = originale), mutato da SEED
};

inline double bandHz (int b) { return kLoHz * std::pow (kHiHz / kLoHz, (double) b / (kBands - 1)); }
inline int bandOf (double hz)
{
    const double x = std::log (hz / kLoHz) / std::log (kHiHz / kLoHz) * (kBands - 1);
    return (int) std::lround (x);
}
inline double midiHz (double m) { return 440.0 * std::pow (2.0, (m - 69.0) / 12.0); }

// seno veloce: ph in giri
inline float fsin (double ph)
{
    ph -= std::floor (ph);
    const float x = (float) ph - 0.5f;                    // -0.5 .. 0.5, sin(2 pi (x + 0.5)) = -sin(2 pi x)
    float y = 8.0f * x - 16.0f * x * std::fabs (x);
    y = 0.775f * y + 0.225f * y * std::fabs (y);
    return -y;
}

struct Rng
{
    uint32_t s = 0x9E3779B9u;
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float uni() { return (float) (next() >> 8) * (1.0f / 16777216.0f); }   // 0..1
    float bi() { return uni() * 2.0f - 1.0f; }
};

//==============================================================================
class Engine
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate > 1000.0 ? sampleRate : 48000.0;
        dtc = kCtl / sr;
        for (int b = 0; b < kBands; ++b)
        {
            auto& B = bands[(size_t) b];
            B = Band{};
            B.fc = bandHz (b);
            // Q piu basso in basso: la banda risponde prima all'attacco della cassa
            const double q = 2.0 + 2.5 * (double) b / (kBands - 1);
            const double w = 2.0 * kPi * std::min (B.fc, 0.45 * sr) / sr;
            const double alpha = std::sin (w) / (2.0 * q);
            const double a0 = 1.0 + alpha;
            B.b0 = alpha / a0; B.a1 = -2.0 * std::cos (w) / a0; B.a2 = (1.0 - alpha) / a0;
            B.atk = 1.0 - std::exp (-1.0 / (0.0006 * sr));
            const double tRel = std::min (0.04, std::max (0.003, 2.5 / B.fc));
            B.rel = 1.0 - std::exp (-1.0 / (tRel * sr));
        }
        for (auto& v : voices) { v = Voice{}; v.howl.assign ((size_t) kHowlBuf, 0.0f); }
        std::memset (mem, 0, sizeof (mem));
        tableSeed = p.patternSeed + 1u;   // la frase si costruisce alla prima nota
        for (auto& a : act) a = 0.0f;
        ctlCount = 0; beat = 0.0; lastStep = -1;
        for (auto& l : lastNote) l = -1.0;
        gateEcho = gateSpore = 1.0; spaceAvg = 1.0;

        const double k = sr / 44100.0;
        static const int apLen[4] = { 142, 107, 379, 277 };
        static const int fdnLen[4] = { 1687, 2053, 2389, 2797 };
        for (int i = 0; i < 4; ++i)
        {
            ap[i].assign ((size_t) std::max (8, (int) (apLen[i] * k)), 0.0f); apPos[i] = 0;
            fdn[i].assign ((size_t) std::max (16, (int) (fdnLen[i] * k)), 0.0f); fdnPos[i] = 0; fdnLp[i] = 0.0f;
        }
        echoL.assign ((size_t) (sr * 2.05) + 8, 0.0f); echoR = echoL; echoPos = 0; echoLpL = echoLpR = 0.0f;
        dcL = dcR = dcLx = dcRx = 0.0;
    }

    void setParams (const Params& np) { p = np; p.rangeLo = std::max (40.0, std::min (p.rangeLo, 12000.0)); p.rangeHi = std::max (p.rangeLo * 1.5, std::min (p.rangeHi, 16000.0)); }
    const Params& params() const { return p; }

    void setTransport (bool isPlaying, double ppq, double tempo)
    {
        if (tempo > 20.0 && tempo < 400.0) bpm = tempo;
        if (isPlaying && ppq >= 0.0) beat = ppq;
        playing = isPlaying;
    }

    void noteOn (int note, double vel)
    {
        for (int i = 0; i < numNotes; ++i) if (notes[i] == note) { held[i] = true; velocity = vel; return; }
        if (numNotes < kMaxNotes) { notes[numNotes] = note; held[numNotes] = true; ++numNotes; }
        velocity = vel;
    }
    void noteOff (int note)
    {
        for (int i = 0; i < numNotes; ++i)
            if (notes[i] == note)
            {
                if (sustain) { held[i] = false; return; }
                removeNote (i); return;
            }
    }
    void setSustain (bool on)
    {
        sustain = on;
        if (! on) for (int i = numNotes - 1; i >= 0; --i) if (! held[i]) removeNote (i);
    }
    void allNotesOff() { numNotes = 0; sustain = false; }
    void reset() { allNotesOff(); for (auto& v : voices) v.active = false; }

    // scL / scR possono essere nullptr (nessun sidechain: tutto lo spazio e libero)
    void render (float* L, float* R, const float* scL, const float* scR, int n)
    {
        int pos = 0;
        while (pos < n)
        {
            const int chunk = std::min (n - pos, kCtl - ctlCount);
            analyse (scL != nullptr ? scL + pos : nullptr, scR != nullptr ? scR + pos : nullptr, chunk);
            float dl[kCtl], dr[kCtl];
            std::memset (dl, 0, sizeof (float) * (size_t) chunk); std::memset (dr, 0, sizeof (float) * (size_t) chunk);
            for (auto& v : voices) if (v.active) renderVoice (v, dl, dr, chunk);
            effects (dl, dr, L + pos, R + pos, chunk);
            pos += chunk; ctlCount += chunk;
            beat += chunk * bpm / (60.0 * sr);
            if (ctlCount >= kCtl) { ctlCount = 0; control(); }
        }
    }

    // --- dati per l'interfaccia ---
    float bandLevel (int b) const { return (float) std::max (0.0, std::min (1.0, (bands[(size_t) b].lv + 72.0) / 72.0)); }
    float bandCol (int b) const { return (float) bands[(size_t) b].col; }
    float bandMem (int b) const { float m = 0; for (int s = 0; s < kSteps; ++s) m = std::max (m, mem[b][s]); return m; }
    float bandAct (int b) const { return act[(size_t) b]; }
    bool bandInRange (int b) const { const double f = bands[(size_t) b].fc; return f >= p.rangeLo * 0.92 && f <= p.rangeHi * 1.08; }
    int activeVoices() const { int c = 0; for (auto& v : voices) if (v.active) ++c; return c; }
    float spaceOpen() const { return (float) spaceAvg; }
    int heldNotes() const { return numNotes; }

private:
    struct Band
    {
        double fc = 1000, b0 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0, atk = 0, rel = 0;
        double env = 0, lv = -120, mask = -120, held = -120, ceil = -120, flo = -120, free = 1, col = 1;
    };

    struct Voice
    {
        bool active = false, releasing = false;
        int mat = Metal, band = 0, slot = 0;
        double f = 440, fcur = 440, age = 0, dur = 0.3, env = 0, life = 1, amp = 0.2, panL = 0.7, panR = 0.7;
        double atkC = 1, relC = 0.999, decay = 0.5, bright = 0.5, dirt = 0.3;
        double ph[6] = {};
        double s1[14] = {}, s2[14] = {}, c[14] = {}, r2[14] = {}, g[14] = {};
        int nRes = 0;
        double lp = 0, dc = 0, dcx = 0, vph = 0, jit = 1, shim = 1, shimT = 1;
        double gn[kGenes] = { 0.5, 0.5, 0.5, 0.5, 0.5, 0.5 };
        double gPh = 0, gHold = 0, gCrack = 0; int gCnt = 0;   // stato dello sporco
        double x0 = 0, x1 = 0, x2 = 0, x3 = 0, x4 = 0;   // valori del materiale calcolati alla nascita
        int wait = 0;             // campioni di prova prima di suonare: se intanto la banda si riempie, la nota non nasce
        int hw = 0;
        std::vector<float> howl;
        Rng rng;
    };

    void removeNote (int i)
    {
        for (int k = i; k < numNotes - 1; ++k) { notes[k] = notes[k + 1]; held[k] = held[k + 1]; if (p.colony != 0) lastNote[k] = lastNote[k + 1]; }
        if (p.colony != 0) lastNote[numNotes - 1] = -1.0;
        --numNotes;
    }

    //==========================================================================
    void analyse (const float* scL, const float* scR, int n)
    {
        if (scL == nullptr)
        {
            for (auto& B : bands) { B.env *= 0.9; B.z1 = B.z2 = 0; }
            return;
        }
        for (int i = 0; i < n; ++i)
        {
            const double x = 0.5 * ((double) scL[i] + (double) (scR != nullptr ? scR[i] : scL[i]));
            for (auto& B : bands)
            {
                const double y = B.b0 * x + B.z1;
                B.z1 = -B.a1 * y + B.z2;
                B.z2 = -B.b0 * x - B.a2 * y;
                const double e = y * y;
                B.env += (e > B.env ? B.atk : B.rel) * (e - B.env);
            }
        }
    }

    //==========================================================================
    void control()
    {
        // 1. livelli in dB e mascheramento
        double peak = -200;
        for (auto& B : bands) { B.lv = 10.0 * std::log10 (B.env * 2.0 + 1.0e-12); peak = std::max (peak, B.lv); }
        for (int b = 0; b < kBands; ++b)
        {
            double m = bands[(size_t) b].lv;
            if (b > 0) m = std::max (m, bands[(size_t) b - 1].lv - 8.0);
            if (b < kBands - 1) m = std::max (m, bands[(size_t) b + 1].lv - 8.0);
            if (b > 1) m = std::max (m, bands[(size_t) b - 2].lv - 18.0);
            if (b < kBands - 2) m = std::max (m, bands[(size_t) b + 2].lv - 18.0);
            bands[(size_t) b].mask = m;
        }
        // ogni banda ricorda il suo "tetto" (sale subito, scende in ~2.5 s) e il suo "pavimento" (scende in ~0.25 s, risale in ~3 s):
        // lo spazio libero si misura dentro l'escursione della banda, non a un livello fisso. Cosi conta poco quanto e forte il sidechain.
        // "held" sale subito e scende in ~30 ms: i buchi di pochi millisecondi (il rumore, le code granulose) non contano come spazio
        const double ceilKeep = std::exp (-dtc / 2.5), floFall = 1.0 - std::exp (-dtc / 0.25), floRise = 1.0 - std::exp (-dtc / 3.0);
        const double heldKeep = std::exp (-dtc / 0.03);
        double peakRef = -120.0;
        for (auto& B : bands)
        {
            B.held = B.mask > B.held ? B.mask : B.mask + (B.held - B.mask) * heldKeep;
            if (B.held > B.ceil) B.ceil = B.held; else B.ceil = B.held + (B.ceil - B.held) * ceilKeep;
            if (B.flo < -100.0 && B.held > -70.0) B.flo = B.held - 6.0;        // primo segnale dopo il silenzio
            B.flo += (B.held < B.flo ? floFall : floRise) * (B.held - B.flo);
            peakRef = std::max (peakRef, B.ceil);
        }

        // 2-3. spazio libero e colonizzazione
        // ABS: silenzio vero, cioe molto sotto il punto piu forte del sidechain (a meta HUNGER 36 dB sotto, al massimo 18)
        const double thrAbs = peakRef - (54.0 - 36.0 * p.hunger);
        // REL: libera quando la banda e nella parte bassa della sua escursione (a meta HUNGER la meta bassa)
        const double thrX = 0.25 + 0.55 * p.hunger;
        const double up = dtc / std::max (0.005, p.growth), down = dtc / std::max (0.0005, p.retreat);
        double sum = 0; int cnt = 0;
        for (int b = 0; b < kBands; ++b)
        {
            auto& B = bands[(size_t) b];
            double fr = std::max (0.0, std::min (1.0, (-66.0 - B.mask) / 6.0 + 0.5));             // silenzio assoluto: sempre libero
            fr = std::max (fr, std::max (0.0, std::min (1.0, (thrAbs - B.mask) / 6.0 + 0.5)));
            if (p.space == Rel)
            {
                const double x = 1.0 - (B.ceil - B.held) / std::max (12.0, B.ceil - B.flo);      // 1 = in cima, 0 = sul pavimento (escursione minima 12 dB: un rumore fermo resta occupato)
                fr = std::max (fr, std::max (0.0, std::min (1.0, (thrX - x) / 0.12 + 0.5)));
            }
            B.free = fr;
            if (! p.freeze)
            {
                if (fr > B.col) B.col = std::min (fr, B.col + up);
                else            B.col = std::max (fr, B.col - down);
            }
            if (bandInRange (b)) { sum += B.col; ++cnt; }
            act[(size_t) b] *= 0.93f;
        }
        spaceAvg = cnt > 0 ? sum / cnt : 1.0;

        // le code degli effetti: si chiudono in fretta quando lo spazio si riempie, si riaprono piano
        const double gTarget = std::min (1.0, spaceAvg * 1.6);
        const double gDown = 1.0 - std::exp (-dtc / std::max (0.002, p.retreat * 1.5));
        gateEcho += (gTarget < gateEcho ? gDown : 1.0 - std::exp (-dtc / 0.03)) * (gTarget - gateEcho);
        gateSpore += (gTarget < gateSpore ? gDown : 1.0 - std::exp (-dtc / std::max (0.05, p.growth * 0.6))) * (gTarget - gateSpore);

        // dove la muffa ha suonato (solo per la mappa): si spegne in ~8 s
        const float md = (float) std::exp (-dtc / 8.0);
        for (int b = 0; b < kBands; ++b) for (int s2 = 0; s2 < kSteps; ++s2) mem[b][s2] *= md;

        // 5. vita: la nota muore se la sua banda si riempie
        const double lifeDown = std::exp (-dtc / (p.retreat * 0.35 + 0.0007)), lifeUp = 1.0 - std::exp (-dtc / 0.005);
        for (auto& v : voices)
        {
            if (! v.active) continue;
            if (v.wait > 0) { if (! p.freeze && bands[(size_t) v.band].free < 0.5) v.active = false; continue; }
            if (bands[(size_t) v.band].col > 0.3) v.life += lifeUp * (1.0 - v.life);
            else { v.life *= lifeDown; if (v.life < 1.0e-3) v.active = false; }
            const float a = (float) (v.env * v.life);
            if (a > act[(size_t) v.band]) act[(size_t) v.band] = a;
        }

        // 4. generazione: una frase di 2 battute sulla griglia di RATE. La frase (quali passi suonano e il giro melodico)
        // nasce dal seme del pattern; il mix decide solo se ogni nota trova spazio. MEMORY = quanto la frase e rispettata.
        if (numNotes > 0)
        {
            if (p.patternSeed != tableSeed) buildPhrase();
            static const double stepLen[6] = { 1.0, 0.5, 1.0 / 3.0, 0.25, 1.0 / 6.0, 0.125 };
            const double len = stepLen[std::max (0, std::min (5, p.rate))];
            const long idx = (long) std::floor (beat / len + 1.0e-6);
            if (idx != lastStep)
            {
                lastStep = idx;
                const int perBar = (int) std::lround (4.0 / len), nSteps = 2 * perBar;
                const int st = (int) (((idx % nSteps) + nSteps) % nSteps);
                const int barStep = ((int) std::floor (std::fmod (std::max (0.0, beat) + 1.0e-6, 4.0) * 4.0)) & (kSteps - 1);
                const double stepSec = len * 60.0 / bpm;
                if (p.form == Voices)
                {
                    if (p.colony == 0) for (int v = 0; v < 3; ++v) voiceStep (v, -1, st, perBar, barStep, stepSec);
                    else for (int i = 0; i < numNotes; ++i) voiceStep (i, i, st, perBar, barStep, stepSec);
                }
                else swarmStep (st, perBar, barStep);
            }
        }
        else lastStep = (long) std::floor (beat / 0.125) - 1000000;   // alla prossima nota si riparte subito
    }

    // numero 0..1 fisso per (seme, a, b, c): la frase e sempre la stessa finche non cambia il seme
    double hu (uint32_t a, uint32_t b, uint32_t c) const
    {
        uint64_t x = (uint64_t) p.patternSeed * 0x9E3779B97F4A7C15ull ^ ((uint64_t) a << 40) ^ ((uint64_t) b << 20) ^ (uint64_t) c;
        x ^= x >> 30; x *= 0xBF58476D1CE4E5B9ull; x ^= x >> 27; x *= 0x94D049BB133111EBull; x ^= x >> 31;
        return (double) (x >> 11) * (1.0 / 9007199254740992.0);
    }
    // con MEMORY al massimo vale sempre la frase; piu in basso, sempre piu spesso, il caso
    double pick (uint32_t a, uint32_t b, uint32_t c) { return rng.uni() < p.memory ? hu (a, b, c) : (double) rng.uni(); }

    // la seconda battuta risponde alla prima: ripete i primi tre quarti e cambia la chiusura
    static int phraseSlot (int st, int perBar) { const int inBar = st % perBar; return (st >= perBar && inBar < (perBar * 3) / 4) ? inBar : st; }

    // accento del passo nella battuta: tempi e controtempi pesano di piu (nell'hardtechno la cassa occupa i tempi, quindi contano i levare)
    static double accent (int st, int perBar)
    {
        const int perBeat = std::max (1, perBar / 4), inBeat = (st % perBar) % perBeat;
        if (inBeat == 0) return (st % perBar) == 0 ? 0.8 : 0.7;
        if (perBeat % 2 == 0 && inBeat == perBeat / 2) return 0.9;
        if (perBeat % 4 == 0 && inBeat % (perBeat / 4) == 0) return 0.5;
        if (perBeat == 3) return 0.55;
        return 0.3;
    }

    void buildPhrase()
    {
        tableSeed = p.patternSeed;
        for (int v = 0; v < kMaxNotes; ++v)
        {
            int w = 0;
            for (int st = 0; st < kPhrase; ++st)
            {
                const double r = hu (7u, (uint32_t) v, (uint32_t) st);
                w += r < 0.28 ? -1 : r < 0.56 ? 1 : r < 0.68 ? 2 : r < 0.8 ? -2 : 0;   // per gradi, ogni tanto un salto
                w = std::max (-4, std::min (4, w));
                walk[v][st] = (int8_t) w;
            }
        }
        for (auto& l : lastNote) l = -1.0;
    }

    double density (int v, bool oneBrain) const
    {
        static const double base[3] = { 0.55, 1.0, 0.8 };
        const double d = 0.2 + 0.65 * p.hunger;
        return oneBrain ? d * base[v] : d * 1.8 / std::sqrt ((double) numNotes + 0.6);
    }

    //==========================================================================
    // VOICES: ogni voce (o colonia) segue la sua frase; se la nota della frase non ha spazio prende la piu vicina libera, o tace
    void voiceStep (int v, int only, int st, int perBar, int barStep, double stepSec)
    {
        const int slot = phraseSlot (st, perBar);
        const double prio = 0.5 * accent (st, perBar) + 0.5 * pick (1u, (uint32_t) v, (uint32_t) slot);
        if (prio <= 1.0 - density (std::min (v, 2), only < 0)) return;

        const double lr = std::log (p.rangeLo), hr = std::log (p.rangeHi);
        const double lo = only < 0 ? std::exp (lr + (hr - lr) * v / 3.0) : p.rangeLo;
        const double hi = only < 0 ? std::exp (lr + (hr - lr) * (v + 1) / 3.0) : p.rangeHi;
        int cand[96]; int nc = 0;
        for (int m = 12; m <= 132 && nc < 96; ++m)
        {
            bool inChord = false;
            for (int i = (only < 0 ? 0 : only); i < (only < 0 ? numNotes : only + 1); ++i) if (((m - notes[i]) % 12 + 12) % 12 == 0) inChord = true;
            const double f = midiHz (m);
            if (inChord && f >= lo && f < hi) cand[nc++] = m;
        }
        if (nc == 0) return;
        const int target = std::max (0, std::min (nc - 1, nc / 2 + walk[v][slot % kPhrase]));
        int best = -1, bestD = 1 << 20;
        const bool free_ = rng.uni() >= p.memory;              // fuori dalla frase: nota libera a caso tra quelle con spazio
        const int randomStart = (int) (rng.uni() * nc);
        for (int k = 0; k < nc; ++k)
        {
            const int i = free_ ? (randomStart + k) % nc : k;
            const int b = bandOf (midiHz (cand[i]));
            if (b < 0 || b >= kBands || bands[(size_t) b].col <= 0.5) continue;
            const int d = free_ ? k : std::abs (i - target) * 2 + (i < target ? 1 : 0);
            if (d < bestD) { bestD = d; best = i; }
        }
        if (best < 0 || (! free_ && bestD > 6)) return;          // la frase non trova posto: meglio tacere che stonare il giro
        const int m = cand[best], b = bandOf (midiHz (m));
        const double prev = lastNote[v] >= 0.0 ? midiHz (lastNote[v]) : 0.0;
        lastNote[v] = m;
        mem[b][barStep] = std::min (1.0f, mem[b][barStep] + 0.35f);
        trigger (midiHz (m), prev, b, stepSec, false);
    }

    // SWARM: granuli sulle armoniche delle note tenute, anche loro sulla griglia e nella frase
    void swarmStep (int st, int perBar, int barStep)
    {
        static const int harm[7] = { 1, 2, 3, 4, 5, 6, 8 };
        const int slot = phraseSlot (st, perBar);
        const int maxG = p.colony == 0 ? 3 : std::min (6, numNotes);
        double fl[160]; int bl[160]; int nf = 0;
        for (int i = 0; i < numNotes; ++i)
        {
            const double f0 = midiHz (notes[i]);
            for (int o = -3; o <= 4; ++o)
                for (int h : harm)
                {
                    const double f = f0 * std::pow (2.0, o) * h;
                    if (f < p.rangeLo || f > p.rangeHi || nf >= 160) continue;
                    const int b = bandOf (f);
                    if (b < 0 || b >= kBands || bands[(size_t) b].col <= 0.5) continue;
                    fl[nf] = f; bl[nf] = b; ++nf;
                }
        }
        if (nf == 0) return;
        const double dens = (0.2 + 0.65 * p.hunger) * 0.85;
        for (int g = 0; g < maxG; ++g)
        {
            const double prio = 0.4 * accent (st, perBar) + 0.6 * pick (3u, (uint32_t) g, (uint32_t) slot);
            if (prio <= 1.0 - dens) continue;
            const int k = std::min (nf - 1, (int) (pick (4u, (uint32_t) g, (uint32_t) slot) * nf));
            mem[bl[k]][barStep] = std::min (1.0f, mem[bl[k]][barStep] + 0.2f);
            trigger (fl[k], 0.0, bl[k], 0.0, true);
        }
    }

    //==========================================================================
    void trigger (double f, double fPrev, int band, double stepSec, bool grain)
    {
        Voice* v = nullptr;
        for (auto& x : voices) if (! x.active) { v = &x; break; }
        if (v == nullptr)
        {
            double low = 1.0e9;   // nessuna voce libera: si riusa la piu debole tra quelle in rilascio
            for (auto& x : voices) if (x.releasing && x.env * x.life < low) { low = x.env * x.life; v = &x; }
            if (v == nullptr || low > 0.05) return;
        }
        // A sotto, B sopra: con BLEND a meta il materiale dipende dal registro
        const double reg = std::log (f / p.rangeLo) / std::log (p.rangeHi / p.rangeLo);
        const double pB = (p.blend - 0.5) * 2.0 + reg;
        const int slot = rng.uni() < pB ? 1 : 0;

        auto howlBuf = std::move (v->howl);
        const uint32_t seed = rng.next();
        *v = Voice{};
        v->howl = std::move (howlBuf);
        v->rng.s = seed | 1u;
        v->active = true; v->slot = slot; v->mat = std::max (0, std::min ((int) kNumMaterials - 1, p.mat[slot]));
        v->band = band; v->f = f; v->fcur = fPrev > 20.0 ? fPrev : f;
        v->decay = p.decay[slot]; v->bright = p.bright[slot]; v->dirt = p.dirt[slot];
        for (int k = 0; k < kGenes; ++k) v->gn[k] = std::max (0.0, std::min (1.0, p.gene[slot][k]));
        auto gx = [v] (int k) { return (v->gn[k] - 0.5) * 2.0; };   // -1 .. 1, 0 = originale
        const double pan = 0.5 + 0.5 * p.spread * v->rng.bi();
        v->panL = std::cos (pan * kPi * 0.5); v->panR = std::sin (pan * kPi * 0.5);
        const double dm = std::pow (2.0, (v->decay - 0.5) * 2.6);          // DECAY: da 0.4x a 2.5x
        // i suoni alti pesano meno: la muffa non deve bucare le orecchie
        const double tilt = std::pow (std::max (0.2, 400.0 / std::max (100.0, f)), 0.35);
        const double vel = 0.35 + 0.65 * velocity;
        double atk = 0.002, rel = 0.05, level = 0.2;
        switch (v->mat)
        {
            case Metal:
            {
                const double t60 = (grain ? 0.5 : 1.6) * dm;
                v->dur = t60 * 0.9; atk = 0.0008; rel = 0.06; level = 0.16;
                // geni: 0 parziali stretti o larghi, 1 battimenti, 2 pari contro dispari, 3 quanto durano gli alti, 4 colpo duro o morbido, 5 quinta sopra / ottava sotto
                static const double ratio[6] = { 1.0, 2.005, 3.012, 4.03, 5.41, 6.8 };
                const double extra = gx (5);
                int k = 0;
                for (int i = 0; i < 7; ++i)
                    for (int d = 0; d < 2; ++d)
                    {
                        if (i == 6 && (d == 1 || std::fabs (extra) < 0.05)) continue;
                        const double rt = i == 6 ? (extra > 0 ? 1.5 : 0.5) : std::pow (ratio[i], 1.0 + 0.3 * gx (0));
                        const double fr = f * rt + (d == 1 ? (0.6 + 2.2 * v->rng.uni()) * std::pow (4.0, gx (1)) : 0.0);
                        if (fr > 0.45 * sr) continue;
                        const double tk = t60 / (1.0 + std::max (0.05, 0.55 + 0.5 * gx (3)) * (i == 6 ? 0 : i));
                        const double r = std::exp (-6.91 / (tk * sr));
                        const double w = 2.0 * kPi * fr / sr;
                        double a = std::pow ((i == 6 ? 1 : i) + 1.0, -std::max (0.1, 1.7 - 1.3 * v->bright - 0.6 * gx (4))) * (d == 1 ? 0.7 : 1.0);
                        if (i == 6) a = 0.6 * std::fabs (extra);
                        else if (i > 0) a *= ((i & 1) != 0) ? 1.0 + 0.8 * gx (2) : 1.0 - 0.8 * gx (2);
                        v->c[k] = 2.0 * r * std::cos (w); v->r2[k] = r * r;
                        v->s1[k] = a * r * std::sin (w); v->s2[k] = 0.0;
                        ++k;
                    }
                v->nRes = k;
                break;
            }
            case Organic:
                v->dur = (grain ? 0.14 : std::max (0.12, stepSec * 0.95)) * dm; atk = 0.012; rel = 0.07 * dm; level = 0.2;
                {
                    // geni: 0 rapporto del modulatore, 1 formante, 2 velocita del vibrato, 3 profondita del vibrato, 4 glide, 5 durata dell'attacco FM
                    static const double mr[8] = { 0.5, 0.75, 1.0, 1.0, 1.0, 1.5, 2.0, 3.0 };
                    v->x0 = mr[std::max (0, std::min (7, (int) std::lround (v->gn[0] * 7.0)))];
                    v->x1 = 3.0 * std::pow (2.0, gx (1));
                    v->x2 = 5.6 * std::pow (2.0, gx (2));
                    v->x3 = 0.007 * (1.0 + gx (3)) * (1.0 + gx (3));
                    v->x4 = 0.045 * std::pow (4.0, gx (4));
                }
                break;
            case Glass:
                v->dur = (grain ? 0.9 : std::max (0.6, stepSec * 5.0)) * dm;
                // geni: 0 scordatura, 1 parziali stretti o larghi, 2 quanto ci mette a gonfiarsi, 3 velocita del luccichio, 4 quinta sopra / ottava sotto, 5 profondita del luccichio
                atk = std::max (0.05, std::min (2.5, 0.4 * v->dur * std::pow (2.5, gx (2)))); rel = (0.3 + 0.9 * v->decay); level = 0.13;
                v->x0 = 0.0025 * std::pow (4.0, gx (0)); v->x1 = 1.0 + 0.2 * gx (1); v->x2 = std::pow (4.0, gx (3)); v->x3 = gx (4); v->x4 = std::max (0.0, gx (5));
                break;
            case Screech:
                v->dur = (grain ? 0.2 : std::max (0.18, stepSec * 1.6)) * dm; atk = 0.004; rel = 0.04; level = 0.15;
                v->nRes = 4;
                break;
            case Howl:
            default:
                v->dur = (grain ? 0.3 : std::max (0.25, stepSec * 2.5)) * dm; atk = 0.025; rel = 0.09; level = 0.17;
                std::fill (v->howl.begin(), v->howl.end(), 0.0f);
                break;
        }
        v->amp = level * tilt * vel;
        v->atkC = 1.0 - std::exp (-1.0 / (atk * sr));
        v->relC = std::exp (-6.91 / (rel * sr));
        v->env = v->mat == Metal ? 1.0 : 0.0;
        v->life = 1.0;
        v->wait = (int) (0.006 * sr);
    }

    //==========================================================================
    void renderVoice (Voice& v, float* L, float* R, int n)
    {
        if (v.wait > 0)
        {
            if (v.wait >= n) { v.wait -= n; return; }
            L += v.wait; R += v.wait; n -= v.wait; v.wait = 0;
        }
        float out[kCtl];
        const double isr = 1.0 / sr;
        switch (v.mat)
        {
            case Metal:
            {
                const double drive = 1.0 + 7.0 * v.dirt * v.dirt;
                const double norm = 1.0 / std::pow (drive, 0.6);
                for (int i = 0; i < n; ++i)
                {
                    double s = 0.0;
                    for (int k = 0; k < v.nRes; ++k)
                    {
                        const double y = v.c[k] * v.s1[k] - v.r2[k] * v.s2[k];
                        v.s2[k] = v.s1[k]; v.s1[k] = y; s += y;
                    }
                    out[i] = (float) (drive > 1.01 ? std::tanh (drive * s * 0.5) * 2.0 * norm : s);
                }
                break;
            }
            case Organic:
            {
                const double gl = 1.0 - std::exp (-isr / v.x4);
                const double idx0 = 1.0 + 3.5 * v.bright, idxT = std::max (0.03, 0.3 * v.dur * std::pow (3.0, (v.gn[5] - 0.5) * 2.0));
                for (int i = 0; i < n; ++i)
                {
                    const double t = v.age + i * isr;
                    v.fcur += gl * (v.f - v.fcur);
                    v.vph += v.x2 * isr;
                    const double vib = 1.0 + v.x3 * std::min (1.0, t / 0.18) * fsin (v.vph);
                    const double fr = v.fcur * vib;
                    v.ph[0] += fr * isr; v.ph[1] += fr * v.x0 * isr;   // modulatore 1:1 nell'originale, timbro quasi vocale
                    v.ph[2] += fr * v.x1 * isr;                          // seconda formante
                    const double idx = idx0 * std::exp (-t / idxT) + 0.35 + 0.5 * v.dirt;
                    const double fb = v.dirt * 0.9 * v.lp;
                    const double m = fsin (v.ph[1] + fb * 0.16);
                    v.lp = m;
                    const double m2 = fsin (v.ph[2]) * 0.25 * v.bright;
                    out[i] = fsin (v.ph[0] + (idx * m + m2) * 0.159155);
                }
                break;
            }
            case Glass:
            {
                const double rat[6] = { 1.0 - v.x0, 1.0 + v.x0, std::pow (2.002, v.x1), std::pow (2.997, v.x1), std::pow (4.012, v.x1), v.x3 > 0 ? 1.5 : 0.5 };
                const double amp[6] = { 0.5, 0.5, 0.38 * v.bright + 0.06, 0.24 * v.bright, 0.14 * v.bright * v.bright, 0.35 * std::fabs (v.x3) };
                const double shC = 1.0 - std::exp (-isr / (0.12 / v.x2));
                const int shMask = v.x2 > 2.0 ? 511 : (v.x2 < 0.5 ? 8191 : 2047);
                const double shDepth = std::min (0.95, v.dirt * 0.8 + v.x4 * 0.7);
                for (int i = 0; i < n; ++i)
                {
                    if ((v.hw++ & shMask) == 0) v.shimT = 1.0 - shDepth * v.rng.uni();   // luccichio lento
                    v.shim += shC * (v.shimT - v.shim);
                    double s = 0.0;
                    for (int k = 0; k < 6; ++k)
                    {
                        const double fr = v.f * rat[k];
                        if (fr > 0.45 * sr || amp[k] < 0.01) continue;
                        v.ph[k] += fr * isr;
                        s += amp[k] * fsin (v.ph[k]);
                    }
                    out[i] = (float) (s * v.shim);
                }
                break;
            }
            case Screech:
            {
                // lamiera strisciata: impulsi a scatti dentro i modi di una barra, saturati; alla fine il fischio sale
                static const double ratio[4] = { 1.0, 2.76, 5.40, 8.93 };
                // geni: 0 modi stretti o larghi (barra, lastra), 1 risonanza, 2 il fischio sale o scende, 3 quando parte il fischio, 4 scatti, 5 peso della fondamentale
                const double gx0 = (v.gn[0] - 0.5) * 2.0, gx1 = (v.gn[1] - 0.5) * 2.0, gx2 = (v.gn[2] - 0.5) * 2.0, gx3 = (v.gn[3] - 0.5) * 2.0, gx4 = (v.gn[4] - 0.5) * 2.0, gx5 = (v.gn[5] - 0.5) * 2.0;
                const double amp[4] = { 0.3 * std::pow (3.0, gx5), 1.0, 0.5 + 0.6 * v.bright, 0.2 + 0.7 * v.bright };
                const double ws = std::max (0.15, std::min (0.9, 0.65 - 0.4 * gx3));
                const double x = (v.age - ws * v.dur) / ((1.0 - ws) * v.dur);
                const double wm = x > 0.0 ? 1.0 + 0.12 * (1.0 + 2.0 * gx2) * std::min (1.0, x) * std::min (1.0, x) : 1.0;
                const double q = (70.0 - 45.0 * v.dirt) * std::pow (3.0, gx1);
                for (int k = 0; k < 4; ++k)
                {
                    const double fr = v.f * std::pow (ratio[k], 1.0 + 0.4 * gx0) * wm;
                    if (fr > 0.45 * sr) { v.g[k] = 0.0; v.c[k] = 0.0; v.r2[k] = 0.0; continue; }
                    const double r = std::exp (-kPi * fr / (q * sr));
                    v.c[k] = 2.0 * r * std::cos (2.0 * kPi * fr / sr); v.r2[k] = r * r; v.g[k] = amp[k];
                }
                const double drive = 1.2 + 5.0 * v.dirt;
                for (int i = 0; i < n; ++i)
                {
                    v.ph[0] += v.f * wm * v.jit * isr;
                    double exc = 0.004 * v.rng.bi();
                    if (v.ph[0] >= 1.0)
                    {
                        v.ph[0] -= 1.0;
                        v.jit = 1.0 + std::min (0.9, (0.05 + 0.5 * v.dirt) * std::pow (3.0, gx4)) * v.rng.bi();
                        exc += 0.55 + 0.45 * v.rng.uni();
                    }
                    double s = 0.0;
                    for (int k = 0; k < 4; ++k)
                    {
                        const double y = v.c[k] * v.s1[k] - v.r2[k] * v.s2[k] + v.g[k] * exc;
                        v.s2[k] = v.s1[k]; v.s1[k] = y; s += y;
                    }
                    out[i] = (float) (std::tanh (drive * s * 0.22) * 0.8);
                }
                break;
            }
            case Howl:
            default:
            {
                // risonanza sulla nota quasi in autoscillazione: si sporca crescendo, glide, vibrato che accelera
                // geni: 0 profondita del vibrato, 1 quanto accelera, 2 piega dell'onda, 3 glide, 4 smorzamento, 5 fiato
                const double hx0 = 0.008 * std::pow (4.0, (v.gn[0] - 0.5) * 2.0), hx1 = 7.0 * std::pow (2.5, (v.gn[1] - 0.5) * 2.0), hx2 = 1.8 * std::pow (2.0, (v.gn[2] - 0.5) * 2.0);
                const double foldMix = std::max (0.0, std::min (1.0, (v.dirt - 0.4) + std::max (0.0, (v.gn[2] - 0.5) * 1.2)));
                const double breath = 0.012 * std::pow (8.0, (v.gn[5] - 0.5) * 2.0);
                const double gl = 1.0 - std::exp (-isr / (0.05 * std::pow (4.0, (v.gn[3] - 0.5) * 2.0)));
                const double lpc = 1.0 - std::exp (-2.0 * kPi * std::min (0.4 * sr, (1800.0 + 9000.0 * v.bright) * std::pow (2.0, (v.gn[4] - 0.5) * 2.0)) * isr);
                const double fbk = 0.985 + 0.0135 * v.decay;
                const int mask = kHowlBuf - 1;
                for (int i = 0; i < n; ++i)
                {
                    const double t = v.age + i * isr;
                    const double prog = std::min (1.0, t / v.dur);
                    v.fcur += gl * (v.f - v.fcur);
                    v.vph += (3.0 + hx1 * prog) * isr;
                    const double fr = v.fcur * (1.0 + hx0 * std::min (1.0, t / 0.15) * fsin (v.vph));
                    double d = sr / fr - 0.6;
                    d = std::max (2.0, std::min ((double) kHowlBuf - 4.0, d));
                    const double rp = (double) v.hw - d;
                    const int i0 = (int) std::floor (rp);
                    const double fracD = rp - i0;
                    const double a = v.howl[(size_t) (i0 & mask)], b = v.howl[(size_t) ((i0 + 1) & mask)];
                    const double rd = a + fracD * (b - a);
                    v.lp += lpc * (rd - v.lp);
                    const double g = 1.04 + (0.5 + 3.5 * v.dirt) * prog;
                    double s = std::tanh (g * v.lp);
                    if (foldMix > 0.0) s += foldMix * (std::sin (hx2 * g * v.lp) - s);
                    const double hp = s - v.dcx + 0.995 * v.dc; v.dcx = s; v.dc = hp;   // niente continua nel ciclo
                    const double exc = v.rng.bi() * (t < 0.03 ? 0.5 * (1.0 - t / 0.03) + breath : breath);
                    v.howl[(size_t) (v.hw & mask)] = (float) (exc + fbk * hp);
                    v.hw = (v.hw + 1) & 0x3fffffff;
                    out[i] = (float) (hp * 0.7);
                }
                break;
            }
        }

        // sporco industriale dentro la nota (prima della somma, cosi gli accordi non diventano pappa).
        // Sotto DIRT 0.12 il materiale resta pulito. SCREECH ha gia il suo attrito.
        if (v.dirt > 0.12 && v.mat != Screech)
        {
            const double k = (v.dirt - 0.12) / 0.88;
            const double isr2 = 1.0 / sr;
            switch (v.mat)
            {
                case Metal:      // lamiera che sbatte: quello che supera la soglia fa ronzare un'onda quadra sulla nota
                    for (int i = 0; i < n; ++i)
                    {
                        v.gPh += v.f * isr2; if (v.gPh >= 1.0) v.gPh -= 1.0;
                        const double x = out[i], over = std::max (0.0, std::fabs (x) - 0.12 * (1.0 - 0.6 * k));
                        out[i] = (float) (x + 1.6 * k * over * (v.gPh < 0.5 ? 1.0 : -1.0));
                    }
                    break;
                case Organic:    // FM che si rompe: si piega, perde bit e campioni
                {
                    const double q = std::pow (2.0, 9.0 - 6.0 * k);
                    const int hold = 1 + (int) (k * 5.0);
                    for (int i = 0; i < n; ++i)
                    {
                        if (v.gCnt++ % hold == 0) v.gHold = std::sin (out[i] * (1.0 + 2.2 * k) * 1.5707963);
                        out[i] = (float) (std::round (v.gHold * q) / q);
                    }
                    break;
                }
                case Glass:      // crepe e ring modulator sull'ottava (resta intonato)
                    for (int i = 0; i < n; ++i)
                    {
                        v.gPh += 2.0 * v.f * isr2; if (v.gPh >= 1.0) v.gPh -= 1.0;
                        v.gCrack *= 0.985;
                        if (v.rng.uni() < 0.0025 * k) v.gCrack = v.rng.bi() * 0.9;
                        const double x = out[i] * (1.0 - 0.7 * k + 0.7 * k * fsin (v.gPh));
                        out[i] = (float) (x + v.gCrack * k * 0.5 * (0.3 + std::fabs (x)));
                    }
                    break;
                default: break;  // HOWL: gia piegato da DIRT nel suo ciclo, qui solo la saturazione
            }
            static const double comp[5] = { 0.45, 0.75, 1.3, 0.0, 0.75 };   // lo sporco non deve abbassare il volume
            const double drive = 1.0 + 5.0 * k * k + 1.5 * k, norm = (1.0 + comp[v.mat] * k) / std::pow (drive, 0.5);
            for (int i = 0; i < n; ++i) out[i] = (float) (std::tanh (drive * out[i] + 0.12 * k) * norm - std::tanh (0.12 * k) * norm);
        }

        const double a = v.amp;
        for (int i = 0; i < n; ++i)
        {
            if (! v.releasing) { v.env += v.atkC * (1.0 - v.env); }
            else v.env *= v.relC;
            const double s = out[i] * v.env * v.life * a;
            L[i] += (float) (s * v.panL); R[i] += (float) (s * v.panR);
        }
        v.age += n / sr;
        if (! v.releasing && v.age >= v.dur) v.releasing = true;
        if (v.releasing && v.env < 1.0e-4) v.active = false;
    }

    //==========================================================================
    static float soft (float x)
    {
        const float a = std::fabs (x);
        if (a <= 0.8f) return x;
        return (x < 0 ? -1.0f : 1.0f) * (0.8f + 0.4f * std::tanh ((a - 0.8f) / 0.4f));
    }

    void effects (const float* dl, const float* dr, float* L, float* R, int n)
    {
        // CORRODE
        const double cAmt = std::max (0.0, std::min (1.0, p.corrodeLink ? p.corrode * std::min (1.0, 0.25 + 1.25 * p.hunger) : p.corrode));
        const double drive = 1.0 + 18.0 * cAmt * cAmt;
        const double norm = 1.0 / std::pow (drive, 0.62);
        const bool doCorrode = cAmt > 0.001;

        // ECHO
        static const double eBeats[4] = { 0.25, 0.5, 0.75, 1.0 };
        const int eLen = (int) echoL.size();
        const int eD = std::max (16, std::min (eLen - 4, (int) (eBeats[std::max (0, std::min (3, p.echoTime))] * 60.0 / bpm * sr)));
        const float eFb = (float) std::min (0.92, p.echoFb), eMix = (float) p.echo;
        const float eLpC = (float) (1.0 - std::exp (-2.0 * kPi * 4500.0 / sr));

        // SPORE
        const double t60 = 0.5 + 7.5 * p.sporeSize * p.sporeSize;
        float fg[4];
        for (int i = 0; i < 4; ++i) fg[i] = (float) std::pow (10.0, -3.0 * (double) fdn[i].size() / (t60 * sr));
        const float damp = (float) (1.0 - std::exp (-2.0 * kPi * (2500.0 + 6000.0 * (1.0 - p.sporeSize)) / sr));
        const float rMix = (float) (p.spore * 1.5 / std::sqrt (1.0 + 0.8 * t60));   // le code lunghe non devono gonfiare il volume
        const float gE = (float) gateEcho, gS = (float) gateSpore, og = (float) p.outGain;
        const double dcK = 1.0 - 2.0 * kPi * 18.0 / sr;

        for (int i = 0; i < n; ++i)
        {
            // niente continua (gli impulsi di SCREECH e i colpi di METAL ne lasciano un po')
            const double hl = dl[i] - dcLx + dcK * dcL; dcLx = dl[i]; dcL = hl;
            const double hr = dr[i] - dcRx + dcK * dcR; dcRx = dr[i]; dcR = hr;
            float l = (float) hl, r = (float) hr;
            if (doCorrode)
            {
                l = (float) (std::tanh (drive * l + 0.15 * cAmt) * norm - std::tanh (0.15 * cAmt) * norm);
                r = (float) (std::tanh (drive * r + 0.15 * cAmt) * norm - std::tanh (0.15 * cAmt) * norm);
            }
            // delay a ping-pong; le ripetizioni che cadono su uno spazio pieno si abbassano
            int rp = echoPos - eD; if (rp < 0) rp += eLen;
            const float el = echoL[(size_t) rp], er = echoR[(size_t) rp];
            echoLpL += eLpC * (el - echoLpL); echoLpR += eLpC * (er - echoLpR);
            echoL[(size_t) echoPos] = l + echoLpR * eFb;
            echoR[(size_t) echoPos] = r + echoLpL * eFb;
            if (++echoPos >= eLen) echoPos = 0;
            const float wl = el * eMix * gE, wr = er * eMix * gE;

            // riverbero: diffusione + 4 linee con matrice di Householder
            float x = 0.5f * (l + r + wl + wr);
            for (int k = 0; k < 4; ++k)
            {
                auto& buf = ap[k]; int& pz = apPos[k];
                const float d = buf[(size_t) pz];
                const float y = d - 0.62f * x;
                buf[(size_t) pz] = x + 0.62f * y;
                if (++pz >= (int) buf.size()) pz = 0;
                x = y;
            }
            float o[4], sum = 0.0f;
            for (int k = 0; k < 4; ++k)
            {
                o[k] = fdn[k][(size_t) fdnPos[k]];
                fdnLp[k] += damp * (o[k] - fdnLp[k]); o[k] = fdnLp[k];
                sum += o[k];
            }
            for (int k = 0; k < 4; ++k)
            {
                fdn[k][(size_t) fdnPos[k]] = x + (o[k] - 0.5f * sum) * fg[k] + 1.0e-20f;
                if (++fdnPos[k] >= (int) fdn[k].size()) fdnPos[k] = 0;
            }
            const float rl = (o[0] + 0.7f * o[2] - 0.3f * o[1]) * rMix * gS;
            const float rr = (o[1] + 0.7f * o[3] - 0.3f * o[0]) * rMix * gS;

            L[i] = soft ((l + wl + rl) * og);
            R[i] = soft ((r + wr + rr) * og);
        }
    }

    //==========================================================================
    double sr = 48000.0, dtc = kCtl / 48000.0, bpm = 120.0, beat = 0.0;
    bool playing = false, sustain = false;
    Params p;
    std::array<Band, kBands> bands;
    std::array<Voice, kMaxVoices> voices;
    float mem[kBands][kSteps] = {};
    int8_t walk[kMaxNotes][kPhrase] = {};
    uint32_t tableSeed = 0u;
    std::array<float, kBands> act {};
    int notes[kMaxNotes] = {}; bool held[kMaxNotes] = {}; int numNotes = 0;
    double velocity = 0.8, lastNote[kMaxNotes] = {};
    int ctlCount = 0; long lastStep = -1;
    double gateEcho = 1.0, gateSpore = 1.0, spaceAvg = 1.0;
    Rng rng;

    std::vector<float> ap[4], fdn[4], echoL, echoR;
    int apPos[4] = {}, fdnPos[4] = {}, echoPos = 0;
    float fdnLp[4] = {}, echoLpL = 0, echoLpR = 0;
    double dcL = 0, dcR = 0, dcLx = 0, dcRx = 0;
};
} // namespace mold
