#include "PluginProcessor.h"
#include "BinaryData.h"
#if ! MOLD_NO_WEBVIEW
 #include "WebEditor.h"
#endif

using APF = juce::AudioParameterFloat;
using APC = juce::AudioParameterChoice;
using APB = juce::AudioParameterBool;
using NR = juce::NormalisableRange<float>;

static NR logRange (float lo, float hi, float centre)
{
    NR r (lo, hi); r.setSkewForCentre (centre); return r;
}

juce::AudioProcessorValueTreeState::ParameterLayout MoldProcessor::createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout l;
    const juce::StringArray mats { "Metal", "Organic", "Glass", "Screech", "Howl" };
    int next = 0;   // i parametri vanno aggiunti nello stesso ordine di pid:: in ParamMap.h, che da anche i valori predefiniti
    auto f = [&] (int i, const juce::String& name, NR range) { jassert (i == next); ++next; l.add (std::make_unique<APF> (juce::ParameterID { pid::names[i], 1 }, name, range, pid::defaults[i])); };
    auto c = [&] (int i, const juce::String& name, const juce::StringArray& items) { jassert (i == next); ++next; l.add (std::make_unique<APC> (juce::ParameterID { pid::names[i], 1 }, name, items, (int) pid::defaults[i])); };
    auto b = [&] (int i, const juce::String& name) { jassert (i == next); ++next; l.add (std::make_unique<APB> (juce::ParameterID { pid::names[i], 1 }, name, pid::defaults[i] > 0.5f)); };

    f (pid::hunger, "HUNGER", NR (0.0f, 1.0f));
    f (pid::growth, "Growth", logRange (50.0f, 2000.0f, 250.0f));        // ms
    f (pid::retreat, "Retreat", logRange (1.0f, 200.0f, 20.0f));         // ms
    c (pid::space, "Space", { "ABS", "REL" });
    b (pid::freeze, "Freeze");
    f (pid::memory, "Memory", NR (0.0f, 1.0f));
    c (pid::form, "Form", { "SWARM", "VOICES" });
    c (pid::rate, "Rate", { "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32" });
    f (pid::rangeLo, "Range Low", logRange (60.0f, 4000.0f, 400.0f));
    f (pid::rangeHi, "Range High", logRange (400.0f, 15000.0f, 3000.0f));
    c (pid::matA, "Material A", mats);
    c (pid::matB, "Material B", mats);
    f (pid::blend, "Blend", NR (0.0f, 1.0f));
    f (pid::decayA, "A Decay", NR (0.0f, 1.0f));
    f (pid::brightA, "A Bright", NR (0.0f, 1.0f));
    f (pid::dirtA, "A Dirt", NR (0.0f, 1.0f));
    f (pid::decayB, "B Decay", NR (0.0f, 1.0f));
    f (pid::brightB, "B Bright", NR (0.0f, 1.0f));
    f (pid::dirtB, "B Dirt", NR (0.0f, 1.0f));
    f (pid::spread, "Spread", NR (0.0f, 1.0f));
    f (pid::spore, "Spore", NR (0.0f, 1.0f));
    f (pid::sporeSize, "Spore Size", NR (0.0f, 1.0f));
    f (pid::echo, "Echo", NR (0.0f, 1.0f));
    c (pid::echoTime, "Echo Time", { "1/16", "1/8", "1/8D", "1/4" });
    f (pid::echoFb, "Echo Feedback", NR (0.0f, 0.9f));
    f (pid::corrode, "Corrode", NR (0.0f, 1.0f));
    b (pid::corrodeLink, "Corrode follows Hunger");
    f (pid::output, "Output", NR (-24.0f, 6.0f));                         // dB
    c (pid::colony, "Colony", { "ONE BRAIN", "PER NOTE" });
    for (int k = 0; k < mold::kGenes; ++k) f (pid::geneA1 + k, "A Gene " + juce::String (k + 1), NR (0.0f, 1.0f));
    for (int k = 0; k < mold::kGenes; ++k) f (pid::geneB1 + k, "B Gene " + juce::String (k + 1), NR (0.0f, 1.0f));
    b (pid::newPattern, "New Pattern");   // da automatizzare: ogni volta che passa da spento ad acceso nasce una frase nuova
    jassert (next == pid::count);
    return l;
}

MoldProcessor::MoldProcessor()
    : AudioProcessor (BusesProperties().withInput ("Sidechain", juce::AudioChannelSet::stereo(), true).withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "MOLD", createLayout())
{
    for (int i = 0; i < pid::count; ++i)
    {
        raws[(size_t) i] = apvts.getRawParameterValue (pid::names[i]);
        params[(size_t) i] = apvts.getParameter (pid::names[i]);
        jassert (raws[(size_t) i] != nullptr && params[(size_t) i] != nullptr);
    }
    for (auto& a : uiCol) a.store (2.0f);
    patternSeed.store ((uint32_t) juce::Random::getSystemRandom().nextInt() | 1u);   // ogni istanza nuova parte con la sua frase   // 2 = nessun blocco audio dall'ultima lettura
    loadFactoryPresets();
    scanUserPresets();
    loadTaste();
}

bool MoldProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    // uscita stereo; l'ingresso e solo il sidechain (spento, mono o stereo)
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo()) return false;
    const auto in = layouts.getMainInputChannelSet();
    return in.isDisabled() || in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo();
}

MoldProcessor::Values MoldProcessor::currentValues() const
{
    Values v;
    for (int i = 0; i < pid::count; ++i) v[(size_t) i] = raws[(size_t) i] != nullptr ? raws[(size_t) i]->load (std::memory_order_relaxed) : 0.0f;
    return v;
}

void MoldProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    for (auto& b : scBuf) b.assign ((size_t) juce::jmax (8192, samplesPerBlock), 0.0f);
    engine.prepare (sampleRate);
    auto prm = paramsFromValues (currentValues().data());
    prm.patternSeed = patternSeed.load();
    engine.setParams (prm);
}

void MoldProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    // sidechain (il mix): l'ingresso arriva negli stessi canali dell'uscita, quindi si copia prima di azzerare
    bool haveSc = false;
    if (getBusCount (true) > 0 && n > 0 && n <= (int) scBuf[0].size())
    {
        const int inCh = getChannelCountOfBus (true, 0);
        if (inCh > 0 && buffer.getNumChannels() >= inCh)
        {
            float pk = 0;
            for (int c = 0; c < 2; ++c)
            {
                const float* src = buffer.getReadPointer (juce::jmin (c, inCh - 1));
                std::copy (src, src + n, scBuf[(size_t) c].begin());
                for (int i = 0; i < n; ++i) pk = juce::jmax (pk, std::abs (src[i]));
            }
            haveSc = true;
            scLevel.store (juce::jmax (pk, scLevel.load (std::memory_order_relaxed) * 0.9f), std::memory_order_relaxed);
        }
    }
    if (! haveSc) scLevel.store (0.0f, std::memory_order_relaxed);
    buffer.clear();
    if (buffer.getNumChannels() < 2 || n == 0) { midi.clear(); return; }

    // NEW PATTERN: dal tasto della pagina o dall'automazione (fronte di salita)
    {
        const bool on = raws[(size_t) pid::newPattern]->load (std::memory_order_relaxed) > 0.5f;
        if ((on && ! lastNewPattern) || newPatternRequest.exchange (false)) patternSeed.store (nextSeed());
        lastNewPattern = on;
    }
    {
        auto prm = paramsFromValues (currentValues().data());
        prm.patternSeed = patternSeed.load (std::memory_order_relaxed);
        engine.setParams (prm);
    }
    bool isPlaying = false; double ppq = -1.0, bpm = currentBpm.load (std::memory_order_relaxed);
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            if (auto b = pos->getBpm()) { bpm = *b; currentBpm.store (bpm, std::memory_order_relaxed); }
            isPlaying = pos->getIsPlaying();
            if (isPlaying) if (auto q = pos->getPpqPosition()) ppq = std::max (0.0, *q);
        }
    hostPlaying.store (isPlaying, std::memory_order_relaxed);
    engine.setTransport (isPlaying && ppq >= 0.0, ppq, bpm);

    float* L = buffer.getWritePointer (0);
    float* R = buffer.getWritePointer (1);
    const float* sl = haveSc ? scBuf[0].data() : nullptr;
    const float* sr2 = haveSc ? scBuf[1].data() : nullptr;
    int pos = 0;
    auto renderTo = [&] (int to)
    {
        if (to > pos) { engine.render (L + pos, R + pos, sl != nullptr ? sl + pos : nullptr, sr2 != nullptr ? sr2 + pos : nullptr, to - pos); pos = to; }
    };
    for (const auto meta : midi)
    {
        renderTo (juce::jlimit (0, n, meta.samplePosition));
        const auto m = meta.getMessage();
        if (m.isNoteOn()) engine.noteOn (m.getNoteNumber(), (double) m.getFloatVelocity());
        else if (m.isNoteOff()) engine.noteOff (m.getNoteNumber());
        else if (m.isController() && m.getControllerNumber() == 64) engine.setSustain (m.getControllerValue() >= 64);
        else if (m.isAllNotesOff() || m.isAllSoundOff()) engine.allNotesOff();
    }
    renderTo (n);
    midi.clear();

    for (int b = 0; b < mold::kBands; ++b)
    {
        // tra due letture dell'interfaccia (30 al secondo) si tiene il picco del mix e il minimo della muffa:
        // cosi una cassa corta si vede sempre come un buco, anche se cade tra due letture
        auto keepMax = [] (std::atomic<float>& a, float x) { float o = a.load (std::memory_order_relaxed); while (x > o && ! a.compare_exchange_weak (o, x, std::memory_order_relaxed)) {} };
        auto keepMin = [] (std::atomic<float>& a, float x) { float o = a.load (std::memory_order_relaxed); while (x < o && ! a.compare_exchange_weak (o, x, std::memory_order_relaxed)) {} };
        keepMax (uiLevel[(size_t) b], engine.bandLevel (b));
        keepMin (uiCol[(size_t) b], engine.bandCol (b));
        keepMax (uiAct[(size_t) b], engine.bandAct (b));
        uiMem[(size_t) b].store (engine.bandMem (b), std::memory_order_relaxed);
    }
    uiSpace.store (engine.spaceOpen(), std::memory_order_relaxed);
    voiceCount.store (engine.activeVoices(), std::memory_order_relaxed);
    noteCount.store (engine.heldNotes(), std::memory_order_relaxed);
}

void MoldProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
    {
        // solo nel progetto: le scelte della pagina e il nome del preset scelto, per ritrovarli quando si riapre
        const auto u = getUiState(); if (u.isNotEmpty()) xml->setAttribute ("ui", u);
        xml->setAttribute ("patternSeed", juce::String ((juce::int64) patternSeed.load()));   // la frase resta quella quando riapri il progetto
        const int cp = currentPreset.load();
        if (cp >= 0 && cp < (int) presets.size()) { xml->setAttribute ("presetName", presets[(size_t) cp].name); xml->setAttribute ("presetUser", presets[(size_t) cp].user ? 1 : 0); }
        copyXmlToBinary (*xml, destData);
    }
}

void MoldProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
    {
        if (! xml->hasTagName (apvts.state.getType())) return;
        if (xml->hasAttribute ("ui")) setUiState (xml->getStringAttribute ("ui"));
        int found = -1;
        if (xml->hasAttribute ("presetName"))
        {
            const auto nm = xml->getStringAttribute ("presetName"); const bool user = xml->getIntAttribute ("presetUser") != 0;
            for (int i = 0; i < (int) presets.size(); ++i) if (presets[(size_t) i].name == nm && presets[(size_t) i].user == user) { found = i; break; }
        }
        if (xml->hasAttribute ("patternSeed")) patternSeed.store ((uint32_t) xml->getStringAttribute ("patternSeed").getLargeIntValue() | 1u);
        xml->removeAttribute ("ui"); xml->removeAttribute ("presetName"); xml->removeAttribute ("presetUser"); xml->removeAttribute ("patternSeed");
        apvts.replaceState (juce::ValueTree::fromXml (*xml));
        currentPreset.store (found);
    }
}

//==============================================================================
void MoldProcessor::setValue (int index, float realValue)
{
    auto* r = params[(size_t) index]; if (r == nullptr) return;
    const float nv = r->convertTo0to1 (realValue);
    if (std::abs (nv - r->getValue()) > 1.0e-6f) { r->beginChangeGesture(); r->setValueNotifyingHost (nv); r->endChangeGesture(); }
}

juce::File MoldProcessor::userPresetFolder() const
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("INFEED").getChildFile ("MOLD").getChildFile ("Presets");
}

void MoldProcessor::loadFactoryPresets()
{
    juce::StringArray lines; lines.addLines (juce::String::fromUTF8 (BinaryData::factory_txt, BinaryData::factory_txtSize));
    Values defaults; for (int i = 0; i < pid::count; ++i) defaults[(size_t) i] = pid::defaults[i];
    for (auto& line : lines)
    {
        juce::StringArray part; part.addTokens (line, "|", "");
        if (part.size() < 3) continue;
        Preset p; p.category = part[0].trim(); p.name = part[1].trim(); p.values = defaults;
        juce::StringArray kv; kv.addTokens (part[2], " ", "");
        for (auto& t : kv)
        {
            const auto id = t.upToFirstOccurrenceOf ("=", false, false);
            for (int i = 0; i < pid::count; ++i) if (id == pid::names[i]) { p.values[(size_t) i] = t.fromFirstOccurrenceOf ("=", false, false).getFloatValue(); break; }
        }
        presets.push_back (std::move (p));
    }
}

void MoldProcessor::scanUserPresets()
{
    presets.erase (std::remove_if (presets.begin(), presets.end(), [] (const Preset& p) { return p.user; }), presets.end());
    auto files = userPresetFolder().findChildFiles (juce::File::findFiles, false, "*.mold");
    files.sort();
    for (auto& f : files) { Preset p; p.user = true; p.category = "USER"; p.name = f.getFileNameWithoutExtension(); p.file = f; presets.push_back (std::move (p)); }
    presetVersion.fetch_add (1);
}

void MoldProcessor::loadPreset (int index)
{
    if (index < 0 || index >= (int) presets.size()) return;
    const auto& p = presets[(size_t) index];
    const float keepOut = params[(size_t) pid::output]->getValue();     // il volume di uscita e una scelta di lavoro, non del preset
    if (p.user)
    {
        if (auto xml = juce::parseXML (p.file))
            if (xml->hasTagName (apvts.state.getType())) apvts.replaceState (juce::ValueTree::fromXml (*xml));
        params[(size_t) pid::output]->setValueNotifyingHost (keepOut);
        params[(size_t) pid::newPattern]->setValueNotifyingHost (0.0f);
    }
    else
    {
        for (int i = 0; i < pid::count; ++i) if (i != pid::output && i != pid::newPattern) setValue (i, p.values[(size_t) i]);
    }
    currentPreset.store (index);
}

bool MoldProcessor::saveUserPreset (const juce::String& name)
{
    const auto clean = juce::File::createLegalFileName (name.trim()).substring (0, 40);
    if (clean.isEmpty()) return false;
    auto xml = apvts.copyState().createXml(); if (xml == nullptr) return false;
    const auto folder = userPresetFolder(); folder.createDirectory();
    if (! folder.getChildFile (clean + ".mold").replaceWithText (xml->toString())) return false;
    scanUserPresets();
    for (int i = 0; i < (int) presets.size(); ++i) if (presets[(size_t) i].user && presets[(size_t) i].name == clean) currentPreset.store (i);
    return true;
}

//==============================================================================
// SEED
MoldProcessor::Taste MoldProcessor::slotTaste (const Values& v, int slot) const
{
    Taste t {};
    t[0] = v[(size_t) (slot == 0 ? pid::matA : pid::matB)];
    for (int k = 0; k < mold::kGenes; ++k) t[(size_t) (1 + k)] = v[(size_t) ((slot == 0 ? pid::geneA1 : pid::geneB1) + k)];
    t[(size_t) (1 + mold::kGenes)] = v[(size_t) (slot == 0 ? pid::decayA : pid::decayB)];
    t[(size_t) (2 + mold::kGenes)] = v[(size_t) (slot == 0 ? pid::brightA : pid::brightB)];
    t[(size_t) (3 + mold::kGenes)] = v[(size_t) (slot == 0 ? pid::dirtA : pid::dirtB)];
    return t;
}

// vicino a quello che e piaciuto (stesso materiale) il punteggio sale, vicino a quello scartato scende
double MoldProcessor::tasteScore (const Taste& t) const
{
    auto near = [&t] (const std::vector<Taste>& list)
    {
        double s = 0.0;
        for (auto& o : list)
        {
            if (std::lround (o[0]) != std::lround (t[0])) continue;
            double d = 0.0; for (int k = 1; k < kTaste; ++k) d += (double) (o[(size_t) k] - t[(size_t) k]) * (o[(size_t) k] - t[(size_t) k]);
            s += std::exp (-d / 0.35);
        }
        return s;
    };
    double same = 0.0;
    for (auto& o : likes) if (std::lround (o[0]) == std::lround (t[0])) same += 0.15;       // un materiale che piace esce piu spesso
    return near (likes) - 1.3 * near (dislikes) + std::min (0.6, same);
}

void MoldProcessor::seed()
{
    const auto cur = currentValues();
    Values best = cur; double bestScore = -1.0e9;
    const bool haveTaste = ! likes.empty() || ! dislikes.empty();
    for (int c = 0; c < (haveTaste ? 24 : 1); ++c)
    {
        Values v = cur;
        for (int slot = 0; slot < 2; ++slot)
        {
            v[(size_t) (slot == 0 ? pid::matA : pid::matB)] = (float) rng.nextInt (mold::kNumMaterials);
            for (int k = 0; k < mold::kGenes; ++k) v[(size_t) ((slot == 0 ? pid::geneA1 : pid::geneB1) + k)] = rng.nextFloat();
            v[(size_t) (slot == 0 ? pid::decayA : pid::decayB)] = 0.2f + 0.65f * rng.nextFloat();
            v[(size_t) (slot == 0 ? pid::brightA : pid::brightB)] = 0.15f + 0.75f * rng.nextFloat();
            v[(size_t) (slot == 0 ? pid::dirtA : pid::dirtB)] = 0.8f * rng.nextFloat() * rng.nextFloat() + 0.1f * rng.nextFloat();
        }
        v[(size_t) pid::blend] = 0.3f + 0.4f * rng.nextFloat();
        const double sc = tasteScore (slotTaste (v, 0)) + tasteScore (slotTaste (v, 1)) + 0.25 * rng.nextDouble();
        if (sc > bestScore) { bestScore = sc; best = v; }
    }
    // SEED tocca solo i materiali: RANGE, SPACE, HUNGER, la forma e gli effetti dipendono dal mix e restano dove sono
    for (int i : { (int) pid::matA, (int) pid::matB, (int) pid::blend, (int) pid::decayA, (int) pid::brightA, (int) pid::dirtA, (int) pid::decayB, (int) pid::brightB, (int) pid::dirtB }) setValue (i, best[(size_t) i]);
    for (int k = 0; k < 2 * mold::kGenes; ++k) setValue (pid::geneA1 + k, best[(size_t) (pid::geneA1 + k)]);
    currentPreset.store (-1);
}

void MoldProcessor::mutate()
{
    const auto cur = currentValues();
    auto nudge = [this] (float x, float amount) { return juce::jlimit (0.0f, 1.0f, x + amount * (rng.nextFloat() + rng.nextFloat() - 1.0f)); };
    for (int k = 0; k < 2 * mold::kGenes; ++k) setValue (pid::geneA1 + k, nudge (cur[(size_t) (pid::geneA1 + k)], 0.22f));
    for (int i : { (int) pid::decayA, (int) pid::brightA, (int) pid::dirtA, (int) pid::decayB, (int) pid::brightB, (int) pid::dirtB }) setValue (i, nudge (cur[(size_t) i], 0.1f));
    currentPreset.store (-1);
}

void MoldProcessor::originalMaterials()
{
    for (int k = 0; k < 2 * mold::kGenes; ++k) setValue (pid::geneA1 + k, 0.5f);
}

void MoldProcessor::rateCurrent (bool like)
{
    const auto cur = currentValues();
    auto& list = like ? likes : dislikes;
    for (int slot = 0; slot < 2; ++slot) list.push_back (slotTaste (cur, slot));
    while (list.size() > 200) list.erase (list.begin());
    tasteLikes.store ((int) likes.size() / 2); tasteDislikes.store ((int) dislikes.size() / 2);
    saveTaste();
    if (! like) seed();   // TRASH: via, e subito un altro
}

juce::File MoldProcessor::tasteFile() const
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("INFEED").getChildFile ("MOLD").getChildFile ("taste.json");
}

void MoldProcessor::loadTaste()
{
    const auto parsed = juce::JSON::parse (tasteFile());
    auto read = [&parsed] (const char* key, std::vector<Taste>& dst)
    {
        if (auto* arr = parsed.getProperty (key, juce::var()).getArray())
            for (auto& row : *arr)
                if (auto* vals = row.getArray(); vals != nullptr && vals->size() == kTaste)
                {
                    Taste t {}; bool ok = true;
                    for (int k = 0; k < kTaste; ++k) { const double x = (double) vals->getReference (k); if (! std::isfinite (x)) ok = false; t[(size_t) k] = (float) x; }
                    if (ok && dst.size() < 200) dst.push_back (t);
                }
    };
    read ("likes", likes); read ("dislikes", dislikes);
    tasteLikes.store ((int) likes.size() / 2); tasteDislikes.store ((int) dislikes.size() / 2);
}

void MoldProcessor::saveTaste()
{
    auto write = [] (const std::vector<Taste>& src)
    {
        juce::Array<juce::var> rows;
        for (auto& t : src) { juce::Array<juce::var> r; for (float x : t) r.add (std::round (x * 1000.0f) / 1000.0f); rows.add (r); }
        return rows;
    };
    auto* o = new juce::DynamicObject();
    o->setProperty ("likes", write (likes)); o->setProperty ("dislikes", write (dislikes));
    const auto file = tasteFile(); file.getParentDirectory().createDirectory();
    file.replaceWithText (juce::JSON::toString (juce::var (o), true));
}

juce::AudioProcessorEditor* MoldProcessor::createEditor()
{
   #if MOLD_NO_WEBVIEW
    return new juce::GenericAudioProcessorEditor (*this);
   #else
    return new WebEditor (*this);
   #endif
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MoldProcessor(); }
