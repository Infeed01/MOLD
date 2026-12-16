#pragma once
#include "PluginProcessor.h"
#include <juce_gui_basics/juce_gui_basics.h>

// Ponte tra il processore e l'interfaccia web (come gli altri plugin INFEED): messaggi "init" e "tick"
// verso la pagina, messaggi "ui" dalla pagina.
class UiBridge
{
public:
    explicit UiBridge (MoldProcessor& p) : proc (p)
    {
        for (auto* prm : proc.getParameters())
            if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (prm)) params.push_back (r);
        lastSent.assign (params.size(), -1.0f);
    }
    ~UiBridge()
    {
        for (auto& id : open) if (auto* r = proc.apvts.getParameter (id)) r->endChangeGesture();
    }

    juce::var makeInit()
    {
        auto* o = new juce::DynamicObject();
        juce::Array<juce::var> list;
        for (size_t i = 0; i < params.size(); ++i)
        {
            auto& r = *params[i];
            auto* p = new juce::DynamicObject();
            const auto& rg = r.getNormalisableRange();
            p->setProperty ("id", r.getParameterID());
            p->setProperty ("name", r.getName (64));
            p->setProperty ("min", rg.start);
            p->setProperty ("max", rg.end);
            p->setProperty ("def", r.getDefaultValue());
            p->setProperty ("n", r.getValue());
            p->setProperty ("v", r.convertFrom0to1 (r.getValue()));
            if (auto* c = dynamic_cast<juce::AudioParameterChoice*> (&r))
            {
                p->setProperty ("type", "choice");
                juce::Array<juce::var> ch;
                for (auto& s : c->choices) ch.add (s);
                p->setProperty ("choices", ch);
            }
            else if (dynamic_cast<juce::AudioParameterBool*> (&r) != nullptr) p->setProperty ("type", "bool");
            else p->setProperty ("type", "float");
            list.add (juce::var (p));
            lastSent[i] = r.getValue();
        }
        lastCol.fill (1.0f);
        o->setProperty ("params", list);
        o->setProperty ("uis", proc.getUiState());
        o->setProperty ("version", JucePlugin_VersionString);
        o->setProperty ("presets", presetList());
        o->setProperty ("preset", proc.currentPreset.load());
        lastPresetVersion = proc.presetVersion.load();
        return juce::var (o);
    }

    juce::var makeTick()
    {
        auto* o = new juce::DynamicObject();
        auto* changed = new juce::DynamicObject();
        bool any = false;
        for (size_t i = 0; i < params.size(); ++i)
        {
            auto& r = *params[i];
            const float n = r.getValue();
            if (std::abs (n - lastSent[i]) > 1.0e-6f)
            {
                lastSent[i] = n;
                changed->setProperty (r.getParameterID(), juce::Array<juce::var> { n, r.convertFrom0to1 (n) });
                any = true;
            }
        }
        if (any) o->setProperty ("p", juce::var (changed)); else delete changed;
        o->setProperty ("bpm", std::round (proc.currentBpm.load() * 100.0) / 100.0);
        o->setProperty ("sc", proc.scLevel.load());
        o->setProperty ("voices", proc.voiceCount.load());
        o->setProperty ("notes", proc.noteCount.load());
        o->setProperty ("space", proc.uiSpace.load());
        o->setProperty ("play", proc.hostPlaying.load());
        o->setProperty ("pat", (int) (proc.patternSeed.load() % 9973u));
        o->setProperty ("preset", proc.currentPreset.load());
        o->setProperty ("likes", proc.tasteLikes.load()); o->setProperty ("dislikes", proc.tasteDislikes.load());
        if (const int pv = proc.presetVersion.load(); pv != lastPresetVersion) { lastPresetVersion = pv; o->setProperty ("presets", presetList()); }
        // la mappa: livello del mix, muffa, memoria e note che suonano, banda per banda
        juce::Array<juce::var> lv, col, mem, act;
        auto q = [] (float x) { return std::round (juce::jlimit (0.0f, 1.0f, x) * 1000.0f) / 1000.0f; };
        for (int b = 0; b < mold::kBands; ++b)
        {
            // si legge e si azzera: il processore ci accumula il picco (mix, note) e il minimo (muffa) fino alla prossima lettura
            const float l = proc.uiLevel[(size_t) b].exchange (0.0f), c = proc.uiCol[(size_t) b].exchange (2.0f), a = proc.uiAct[(size_t) b].exchange (0.0f);
            if (c <= 1.5f) { lastLv[(size_t) b] = l; lastCol[(size_t) b] = c; lastAct[(size_t) b] = a; }   // se l'audio e fermo resta l'ultima immagine
            lv.add (q (lastLv[(size_t) b])); col.add (q (lastCol[(size_t) b]));
            mem.add (q (proc.uiMem[(size_t) b].load())); act.add (q (lastAct[(size_t) b]));
        }
        o->setProperty ("lv", lv); o->setProperty ("col", col); o->setProperty ("mem", mem); o->setProperty ("act", act);
        return juce::var (o);
    }

    void handle (const juce::var& msg)
    {
        const auto t = msg.getProperty ("t", "").toString();
        if (t == "uistate") { proc.setUiState (msg.getProperty ("s", "").toString()); return; }
        if (t == "preset") { proc.loadPreset ((int) msg.getProperty ("i", -1)); return; }
        if (t == "savePreset") { proc.saveUserPreset (msg.getProperty ("name", "").toString()); return; }
        if (t == "seed") { proc.seed(); return; }
        if (t == "newPattern") { proc.newPatternRequest.store (true); return; }
        if (t == "mutate") { proc.mutate(); return; }
        if (t == "original") { proc.originalMaterials(); return; }
        if (t == "rate") { proc.rateCurrent ((bool) msg.getProperty ("like", false)); return; }
        const auto id = msg.getProperty ("id", "").toString();
        auto* r = id.isNotEmpty() ? proc.apvts.getParameter (id) : nullptr;
        if (r == nullptr) return;
        if (t == "begin") { if (! open.contains (id)) { open.add (id); r->beginChangeGesture(); } }
        else if (t == "end") { if (open.contains (id)) { open.removeString (id); r->endChangeGesture(); } }
        else if (t == "set")
        {
            const auto nv = msg.getProperty ("n", juce::var());
            if (! (nv.isDouble() || nv.isInt() || nv.isInt64()) || ! std::isfinite ((double) nv)) return;   // messaggio malformato: ignorato
            const float n = juce::jlimit (0.0f, 1.0f, (float) (double) nv);
            if (! open.contains (id)) { r->beginChangeGesture(); r->setValueNotifyingHost (n); r->endChangeGesture(); }
            else r->setValueNotifyingHost (n);
        }
    }

private:
    juce::var presetList() const
    {
        juce::Array<juce::var> all;
        for (int i = 0; i < proc.getNumPresets(); ++i)
        {
            const auto& p = proc.getPreset (i);
            auto* o = new juce::DynamicObject();
            o->setProperty ("n", p.name); o->setProperty ("c", p.category); o->setProperty ("u", p.user);
            all.add (juce::var (o));
        }
        return all;
    }

    int lastPresetVersion = 0;
    std::array<float, mold::kBands> lastLv {}, lastCol {}, lastAct {};
    MoldProcessor& proc;
    std::vector<juce::RangedAudioParameter*> params;
    std::vector<float> lastSent;
    juce::StringArray open;
};
