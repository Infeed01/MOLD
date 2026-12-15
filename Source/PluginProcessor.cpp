#include "PluginProcessor.h"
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
    auto f = [&l] (const juce::String& id, const juce::String& name, NR range, float def) { l.add (std::make_unique<APF> (juce::ParameterID { id, 1 }, name, range, def)); };
    auto c = [&l] (const juce::String& id, const juce::String& name, const juce::StringArray& items, int def) { l.add (std::make_unique<APC> (juce::ParameterID { id, 1 }, name, items, def)); };
    auto b = [&l] (const juce::String& id, const juce::String& name, bool def) { l.add (std::make_unique<APB> (juce::ParameterID { id, 1 }, name, def)); };

    // stesso ordine di pid:: in ParamMap.h
    f ("hunger", "HUNGER", NR (0.0f, 1.0f), 0.5f);
    f ("growth", "Growth", logRange (50.0f, 2000.0f, 250.0f), 90.0f);       // ms
    f ("retreat", "Retreat", logRange (1.0f, 200.0f, 20.0f), 12.0f);       // ms
    c ("space", "Space", { "ABS", "REL" }, 1);
    b ("freeze", "Freeze", false);
    f ("memory", "Memory", NR (0.0f, 1.0f), 0.0f);
    c ("form", "Form", { "SWARM", "VOICES" }, 1);
    c ("rate", "Rate", { "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32" }, 3);
    f ("rangeLo", "Range Low", logRange (60.0f, 4000.0f, 400.0f), 150.0f);
    f ("rangeHi", "Range High", logRange (400.0f, 15000.0f, 3000.0f), 6000.0f);
    c ("matA", "Material A", mats, mold::Howl);
    c ("matB", "Material B", mats, mold::Organic);
    f ("blend", "Blend", NR (0.0f, 1.0f), 0.5f);
    f ("decayA", "A Decay", NR (0.0f, 1.0f), 0.5f);
    f ("brightA", "A Bright", NR (0.0f, 1.0f), 0.5f);
    f ("dirtA", "A Dirt", NR (0.0f, 1.0f), 0.3f);
    f ("decayB", "B Decay", NR (0.0f, 1.0f), 0.5f);
    f ("brightB", "B Bright", NR (0.0f, 1.0f), 0.5f);
    f ("dirtB", "B Dirt", NR (0.0f, 1.0f), 0.3f);
    f ("spread", "Spread", NR (0.0f, 1.0f), 0.6f);
    f ("spore", "Spore", NR (0.0f, 1.0f), 0.25f);
    f ("sporeSize", "Spore Size", NR (0.0f, 1.0f), 0.55f);
    f ("echo", "Echo", NR (0.0f, 1.0f), 0.15f);
    c ("echoTime", "Echo Time", { "1/16", "1/8", "1/8D", "1/4" }, 1);
    f ("echoFb", "Echo Feedback", NR (0.0f, 0.9f), 0.45f);
    f ("corrode", "Corrode", NR (0.0f, 1.0f), 0.0f);
    b ("corrodeLink", "Corrode follows Hunger", false);
    f ("output", "Output", NR (-24.0f, 6.0f), 0.0f);                          // dB
    return l;
}

MoldProcessor::MoldProcessor()
    : AudioProcessor (BusesProperties().withInput ("Sidechain", juce::AudioChannelSet::stereo(), true).withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "MOLD", createLayout())
{
    for (int i = 0; i < pid::count; ++i)
    {
        raws[(size_t) i] = apvts.getRawParameterValue (pid::names[i]);
        jassert (raws[(size_t) i] != nullptr);
    }
    for (auto& a : uiCol) a.store (1.0f);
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
    engine.setParams (paramsFromValues (currentValues().data()));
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

    engine.setParams (paramsFromValues (currentValues().data()));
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
        uiLevel[(size_t) b].store (engine.bandLevel (b), std::memory_order_relaxed);
        uiCol[(size_t) b].store (engine.bandCol (b), std::memory_order_relaxed);
        uiMem[(size_t) b].store (engine.bandMem (b), std::memory_order_relaxed);
        uiAct[(size_t) b].store (engine.bandAct (b), std::memory_order_relaxed);
    }
    uiSpace.store (engine.spaceOpen(), std::memory_order_relaxed);
    voiceCount.store (engine.activeVoices(), std::memory_order_relaxed);
    noteCount.store (engine.heldNotes(), std::memory_order_relaxed);
}

void MoldProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
    {
        const auto u = getUiState(); if (u.isNotEmpty()) xml->setAttribute ("ui", u);
        copyXmlToBinary (*xml, destData);
    }
}

void MoldProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
    {
        if (xml->hasTagName (apvts.state.getType()))
        {
            if (xml->hasAttribute ("ui")) setUiState (xml->getStringAttribute ("ui"));
            xml->removeAttribute ("ui");
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
        }
    }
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
