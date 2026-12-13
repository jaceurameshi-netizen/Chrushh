#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>

class CrushThisAudioProcessor : public juce::AudioProcessor
{
public:
    CrushThisAudioProcessor();
    ~CrushThisAudioProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Crush This"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState apvts;

private:
    static constexpr int kChunk = 512;
    static constexpr int kRing  = 4096;
    static constexpr double kBeats[11] = { 4.0, 2.0, 1.0, 0.5, 0.25, 0.125, 1.5, 0.75,
                                           2.0 / 3.0, 1.0 / 3.0, 1.0 / 6.0 };

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

    void processChunk (juce::AudioBuffer<float>& buffer, int start, int n, double bpm, int osIdx);
    float lfoShape (int wave, double p, int lfoIdx, int ch);
    float processFilter (int ch, float x, float freqNorm, float res);

    float modOf (int dest, int ch, int i) const
    {
        const float amt = modAmt[dest]->load();
        if (amt == 0.0f)
            return 0.0f;
        const int src = juce::jlimit (0, 1, (int) std::lround (modSrc[dest]->load()));
        return lfoVal[src][ch][i] * amt * lfoDepthCache[src];
    }

    // parameter pointers
    std::atomic<float> *drive = nullptr, *character = nullptr, *osMode = nullptr;
    std::atomic<float> *crush = nullptr, *dither = nullptr, *ditherMode = nullptr;
    std::atomic<float> *downsample = nullptr, *jitter = nullptr, *jitterMode = nullptr;
    std::atomic<float> *filterOn = nullptr, *filterType = nullptr, *filterFreq = nullptr,
                       *filterRes = nullptr, *filterPos = nullptr;
    std::atomic<float> *compOn = nullptr, *compAmt = nullptr, *phat = nullptr;
    std::atomic<float> *dryOn = nullptr, *wetOn = nullptr, *dryLevel = nullptr,
                       *wetLevel = nullptr, *outGain = nullptr;

    struct LfoParams
    {
        std::atomic<float> *rate = nullptr, *sync = nullptr, *div = nullptr,
                           *depth = nullptr, *phase = nullptr, *wave = nullptr;
    };
    LfoParams lfo[2];
    std::atomic<float>* modSrc[5] = {};
    std::atomic<float>* modAmt[5] = {};

    // DSP state
    double sr = 44100.0;

    struct LfoState
    {
        double phase = 0.0;
        float rnd[2] = { 0.0f, 0.0f };
        double lastP[2] = { 0.0, 0.0 };
    };
    LfoState lfoState[2];

    struct Svf { float ic1 = 0.0f, ic2 = 0.0f; };
    Svf svf[2];

    std::vector<float> combBuf[2];
    int combW[2] = { 0, 0 };

    struct Clock { float counter = 0.0f, period = 1.0f, held = 0.0f; };
    Clock clk[2];

    float compEnv = 0.0f;
    juce::Random rng;

    std::array<std::unique_ptr<juce::dsp::Oversampling<float>>, 3> oversamplers;
    juce::AudioBuffer<float> driveBuf { 2, kChunk };

    float dryRing[2][kRing] = {};
    int dryW = 0;
    int currentLatency = 0;

    float lfoVal[2][2][kChunk] = {};
    float lfoDepthCache[2] = { 0.0f, 0.0f };
    float xBuf[2][kChunk] = {};
    float gBuf[2][kChunk] = {};

    int fType = 0;
    float fFreqNorm = 0.5f, fRes = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CrushThisAudioProcessor)
};
