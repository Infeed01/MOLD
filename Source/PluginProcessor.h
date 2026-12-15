#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "MoldEngine.h"
#include "ParamMap.h"
#include <array>
#include <atomic>

class MoldProcessor : public juce::AudioProcessor, public juce::VST3ClientExtensions
{
public:
    using Values = std::array<float, pid::count>;

    MoldProcessor();
    ~MoldProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    bool getPluginHasMainInput() const override { return false; }   // VST3: l'ingresso e un sidechain, non un ingresso principale
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "MOLD"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 10.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "Init"; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState apvts;
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

    // dati per l'interfaccia (scritti dal thread audio, letti dal timer dell'interfaccia)
    std::array<std::atomic<float>, mold::kBands> uiLevel {}, uiCol {}, uiMem {}, uiAct {};
    std::atomic<float> scLevel { 0.0f }, uiSpace { 1.0f };
    std::atomic<int> voiceCount { 0 }, noteCount { 0 };
    std::atomic<double> currentBpm { 120.0 };
    std::atomic<bool> hostPlaying { false };

    // scelte della pagina che non sono parametri: si salvano con il progetto
    juce::String getUiState() const { const juce::SpinLock::ScopedLockType l (uiLock); return uiState; }
    void setUiState (const juce::String& s) { const juce::SpinLock::ScopedLockType l (uiLock); uiState = s; }

private:
    Values currentValues() const;

    mold::Engine engine;
    std::array<std::atomic<float>*, pid::count> raws {};
    std::array<std::vector<float>, 2> scBuf;
    mutable juce::SpinLock uiLock; juce::String uiState;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MoldProcessor)
};
