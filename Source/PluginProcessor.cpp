#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>

namespace
{
    inline float clamp01 (float v) noexcept { return juce::jlimit (0.0f, 1.0f, v); }

    // tanh saturation, optionally blended toward a sine "fold" for extra harmonics
    inline float driveShape (float x, float g, float character) noexcept
    {
        const float v   = x * g;
        const float sat = std::tanh (v) / std::tanh (g);
        if (character <= 0.0f)
            return sat;
        return sat + (std::sin (v) - sat) * (character * 0.5f);
    }
}

//==============================================================================
juce::AudioProcessorValueTreeState::ParameterLayout CrushThisAudioProcessor::createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    auto F = [&layout] (const juce::String& id, const juce::String& name, float lo, float hi, float def,
                        float skew = 1.0f, const juce::String& unit = {})
    {
        layout.add (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID { id, 1 }, name,
            juce::NormalisableRange<float> (lo, hi, 0.0f, skew), def,
            juce::AudioParameterFloatAttributes().withLabel (unit)));
    };

    auto C = [&layout] (const juce::String& id, const juce::String& name, const juce::StringArray& items, int def)
    {
        layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id, 1 }, name, items, def));
    };

    auto B = [&layout] (const juce::String& id, const juce::String& name, bool def)
    {
        layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { id, 1 }, name, def));
    };

    // Drive
    F ("drive", "Drive", 0.0f, 1.0f, 0.25f);
    F ("character", "Drive Character", 0.0f, 1.0f, 0.0f);
    C ("os", "Drive Oversampling", { "Off", "2x", "4x", "8x" }, 1);

    // Crush + dither
    F ("crush", "Crush", 0.0f, 1.0f, 0.3f);
    F ("dither", "Dither", 0.0f, 1.0f, 0.0f);
    C ("ditherMode", "Dither Mode", { "Shared", "Per-Channel" }, 0);

    // Downsample + jitter
    F ("downsample", "Downsample", 0.0f, 1.0f, 0.1f);
    F ("jitter", "Jitter", 0.0f, 1.0f, 0.0f);
    C ("jitterMode", "Jitter Mode", { "Shared", "Per-Channel" }, 0);

    // Filter
    B ("filterOn", "Filter On", false);
    C ("filterType", "Filter Type", { "Low-pass", "High-pass", "Band-pass", "Comb" }, 0);
    F ("filterFreq", "Filter Frequency", 20.0f, 20000.0f, 1000.0f, 0.3f, "Hz");
    F ("filterRes", "Filter Resonance", 0.0f, 1.0f, 0.2f);
    C ("filterPos", "Filter Position", { "Pre (In)", "Post (Out)" }, 1);

    // LFOs
    const juce::StringArray divs { "1/1", "1/2", "1/4", "1/8", "1/16", "1/32",
                                   "1/4 dotted", "1/8 dotted", "1/4 triplet", "1/8 triplet", "1/16 triplet" };
    const juce::StringArray waves { "Sine", "Square", "Triangle", "Random", "Ramp Up", "Ramp Down" };

    for (const char* pfx : { "lfoA", "lfoB" })
    {
        const juce::String p (pfx);
        const juce::String n = (p == "lfoA") ? "LFO A " : "LFO B ";
        F (p + "Rate", n + "Rate", 0.01f, 20.0f, 1.0f, 0.4f, "Hz");
        B (p + "Sync", n + "Sync", false);
        C (p + "Div", n + "Sync Division", divs, 2);
        F (p + "Depth", n + "Global Depth", 0.0f, 1.0f, 0.5f);
        F (p + "Phase", n + "Stereo Phase", 0.0f, 180.0f, 0.0f, 1.0f, "deg");
        C (p + "Wave", n + "Waveform", waves, 0);
    }

    // Modulation destinations
    const char* modIds[5]   = { "Drive", "Crush", "Down", "FFreq", "FRes" };
    const char* modNames[5] = { "Drive", "Crush", "Downsample", "Filter Freq", "Filter Res" };
    for (int d = 0; d < 5; ++d)
    {
        C (juce::String ("mod") + modIds[d] + "Src", juce::String ("Mod ") + modNames[d] + " Source", { "LFO A", "LFO B" }, 0);
        F (juce::String ("mod") + modIds[d] + "Amt", juce::String ("Mod ") + modNames[d] + " Depth", -1.0f, 1.0f, 0.0f);
    }

    // Compressor
    B ("compOn", "Compressor On", false);
    F ("compAmt", "Compressor Amount", 0.0f, 1.0f, 0.3f);
    B ("phat", "Phat Mode", false);

    // Mix
    B ("dryOn", "Dry On", false);
    F ("dryLevel", "Dry Level", -60.0f, 6.0f, 0.0f, 1.0f, "dB");
    B ("wetOn", "Wet On", true);
    F ("wetLevel", "Wet Level", -60.0f, 6.0f, 0.0f, 1.0f, "dB");
    F ("outGain", "Output", -24.0f, 12.0f, 0.0f, 1.0f, "dB");

    return layout;
}

//==============================================================================
CrushThisAudioProcessor::CrushThisAudioProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "STATE", createLayout())
{
    auto get = [this] (const juce::String& id) { return apvts.getRawParameterValue (id); };

    drive = get ("drive");
    character = get ("character");
    osMode = get ("os");
    crush = get ("crush");
    dither = get ("dither");
    ditherMode = get ("ditherMode");
    downsample = get ("downsample");
    jitter = get ("jitter");
    jitterMode = get ("jitterMode");
    filterOn = get ("filterOn");
    filterType = get ("filterType");
    filterFreq = get ("filterFreq");
    filterRes = get ("filterRes");
    filterPos = get ("filterPos");
    compOn = get ("compOn");
    compAmt = get ("compAmt");
    phat = get ("phat");
    dryOn = get ("dryOn");
    wetOn = get ("wetOn");
    dryLevel = get ("dryLevel");
    wetLevel = get ("wetLevel");
    outGain = get ("outGain");

    const char* prefixes[2] = { "lfoA", "lfoB" };
    for (int l = 0; l < 2; ++l)
    {
        const juce::String p (prefixes[l]);
        lfo[l].rate  = get (p + "Rate");
        lfo[l].sync  = get (p + "Sync");
        lfo[l].div   = get (p + "Div");
        lfo[l].depth = get (p + "Depth");
        lfo[l].phase = get (p + "Phase");
        lfo[l].wave  = get (p + "Wave");
    }

    const char* modIds[5] = { "Drive", "Crush", "Down", "FFreq", "FRes" };
    for (int d = 0; d < 5; ++d)
    {
        modSrc[d] = get (juce::String ("mod") + modIds[d] + "Src");
        modAmt[d] = get (juce::String ("mod") + modIds[d] + "Amt");
    }
}

//==============================================================================
bool CrushThisAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainInputChannelSet()  == juce::AudioChannelSet::stereo()
        && layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void CrushThisAudioProcessor::prepareToPlay (double sampleRate, int)
{
    sr = sampleRate;

    for (int s = 0; s < 3; ++s)
    {
        oversamplers[(size_t) s] = std::make_unique<juce::dsp::Oversampling<float>> (
            2, (size_t) (s + 1),
            juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true);
        oversamplers[(size_t) s]->initProcessing ((size_t) kChunk);
        oversamplers[(size_t) s]->reset();
    }

    const int combSize = (int) (sampleRate / 20.0) + 8;
    for (int ch = 0; ch < 2; ++ch)
    {
        combBuf[ch].assign ((size_t) combSize, 0.0f);
        combW[ch] = 0;
        svf[ch] = {};
        clk[ch] = {};
        std::fill (std::begin (dryRing[ch]), std::end (dryRing[ch]), 0.0f);
    }

    for (auto& l : lfoState)
        l = {};

    compEnv = 0.0f;
    dryW = 0;
    currentLatency = 0;
    setLatencySamples (0);
}

//==============================================================================
float CrushThisAudioProcessor::lfoShape (int wave, double p, int l, int ch)
{
    switch (wave)
    {
        case 0:  return (float) std::sin (2.0 * juce::MathConstants<double>::pi * p);
        case 1:  return p < 0.5 ? 1.0f : -1.0f;
        case 2:  return (float) (1.0 - 4.0 * std::abs (p - 0.5));
        case 3:
        {
            auto& st = lfoState[l];
            if (p < st.lastP[ch])
                st.rnd[ch] = rng.nextFloat() * 2.0f - 1.0f;
            st.lastP[ch] = p;
            return st.rnd[ch];
        }
        case 4:  return (float) (2.0 * p - 1.0);
        default: return (float) (1.0 - 2.0 * p);
    }
}

float CrushThisAudioProcessor::processFilter (int ch, float x, float freqNorm, float res)
{
    const float f = 20.0f * std::pow (1000.0f, freqNorm);

    if (fType < 3)
    {
        const float fc = juce::jmin (f, (float) (0.45 * sr));
        const float g  = std::tan (juce::MathConstants<float>::pi * fc / (float) sr);
        const float k  = 2.0f - 1.96f * res;
        const float a1 = 1.0f / (1.0f + g * (g + k));
        const float a2 = g * a1;
        const float a3 = g * a2;

        auto& s = svf[ch];
        const float v3 = x - s.ic2;
        const float v1 = a1 * s.ic1 + a2 * v3;
        const float v2 = s.ic2 + a2 * s.ic1 + a3 * v3;
        s.ic1 = 2.0f * v1 - s.ic1;
        s.ic2 = 2.0f * v2 - s.ic2;

        float out;
        if (fType == 0)      out = v2;
        else if (fType == 1) out = x - k * v1 - v2;
        else                 out = k * v1;

        if (! std::isfinite (out))
        {
            s.ic1 = s.ic2 = 0.0f;
            out = 0.0f;
        }
        return out;
    }

    // comb filter (feedback)
    auto& buf = combBuf[ch];
    const int size = (int) buf.size();
    if (size < 16)
        return x;

    const float delay = juce::jlimit (2.0f, (float) (size - 2), (float) (sr / f));
    const float fb = res * 0.92f;

    float rp = (float) combW[ch] - delay;
    if (rp < 0.0f)
        rp += (float) size;

    const int i0 = juce::jlimit (0, size - 1, (int) rp);
    const int i1 = (i0 + 1 >= size) ? 0 : i0 + 1;
    const float frac = rp - (float) i0;

    const float d = buf[(size_t) i0] * (1.0f - frac) + buf[(size_t) i1] * frac;
    const float y = x + fb * d;

    buf[(size_t) combW[ch]] = std::isfinite (y) ? y : 0.0f;
    combW[ch] = (combW[ch] + 1 >= size) ? 0 : combW[ch] + 1;

    return y * (1.0f - 0.4f * fb);
}

//==============================================================================
void CrushThisAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    if (buffer.getNumChannels() < 2)
        return;

    double bpm = 120.0;
    if (auto* ph = getPlayHead())
    {
        auto pos = ph->getPosition();
        if (pos.hasValue())
        {
            auto b = pos->getBpm();
            if (b.hasValue() && *b > 1.0)
                bpm = *b;
        }
    }

    const int osIdx = juce::jlimit (0, 3, (int) std::lround (osMode->load()));
    const int latency = osIdx > 0
        ? (int) std::lround (oversamplers[(size_t) (osIdx - 1)]->getLatencyInSamples())
        : 0;

    if (latency != currentLatency)
    {
        currentLatency = latency;
        setLatencySamples (latency);
    }

    const int total = buffer.getNumSamples();
    for (int start = 0; start < total; start += kChunk)
        processChunk (buffer, start, juce::jmin (kChunk, total - start), bpm, osIdx);
}

void CrushThisAudioProcessor::processChunk (juce::AudioBuffer<float>& buffer, int start, int n,
                                            double bpm, int osIdx)
{
    float* io[2] = { buffer.getWritePointer (0, start), buffer.getWritePointer (1, start) };

    // ---- remember the input for the dry path
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < n; ++i)
            dryRing[ch][(dryW + i) & (kRing - 1)] = io[ch][i];

    // ---- 1. LFOs
    for (int l = 0; l < 2; ++l)
    {
        const auto& L = lfo[l];
        double hz;
        if (L.sync->load() > 0.5f)
        {
            const int div = juce::jlimit (0, 10, (int) std::lround (L.div->load()));
            hz = (bpm / 60.0) / kBeats[div];
        }
        else
        {
            hz = (double) L.rate->load();
        }

        const double inc = hz / sr;
        const double off = (double) L.phase->load() / 360.0;
        const int wave = juce::jlimit (0, 5, (int) std::lround (L.wave->load()));
        lfoDepthCache[l] = L.depth->load();

        for (int i = 0; i < n; ++i)
        {
            for (int ch = 0; ch < 2; ++ch)
            {
                double p = lfoState[l].phase + (ch == 1 ? off : 0.0);
                p -= std::floor (p);
                lfoVal[l][ch][i] = lfoShape (wave, p, l, ch);
            }
            lfoState[l].phase += inc;
            lfoState[l].phase -= std::floor (lfoState[l].phase);
        }
    }

    // ---- filter setup
    const bool fOn  = filterOn->load() > 0.5f;
    const bool preF = fOn && filterPos->load() < 0.5f;
    const bool postF = fOn && ! preF;
    fType = juce::jlimit (0, 3, (int) std::lround (filterType->load()));
    fFreqNorm = std::log (juce::jlimit (20.0f, 20000.0f, filterFreq->load()) / 20.0f) / std::log (1000.0f);
    fRes = filterRes->load();

    // ---- 2. pre-filter + per-sample drive gain
    const float driveBase = drive->load();
    for (int i = 0; i < n; ++i)
    {
        for (int ch = 0; ch < 2; ++ch)
        {
            float x = io[ch][i];
            if (preF)
                x = processFilter (ch, x, clamp01 (fFreqNorm + modOf (3, ch, i)), clamp01 (fRes + modOf (4, ch, i)));
            xBuf[ch][i] = x;

            const float d = clamp01 (driveBase + modOf (0, ch, i));
            gBuf[ch][i] = std::pow (10.0f, d * 36.0f / 20.0f);
        }
    }

    // ---- 3. drive (optionally oversampled)
    const float charAmt = character->load();
    if (osIdx == 0)
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < n; ++i)
                xBuf[ch][i] = driveShape (xBuf[ch][i], gBuf[ch][i], charAmt);
    }
    else
    {
        auto& os = *oversamplers[(size_t) (osIdx - 1)];
        const int factor = 1 << osIdx;

        for (int ch = 0; ch < 2; ++ch)
            std::copy (xBuf[ch], xBuf[ch] + n, driveBuf.getWritePointer (ch));

        juce::dsp::AudioBlock<float> block (driveBuf.getArrayOfWritePointers(), 2, (size_t) n);
        auto up = os.processSamplesUp (block);
        const int upN = (int) up.getNumSamples();

        for (int ch = 0; ch < 2; ++ch)
        {
            float* d = up.getChannelPointer ((size_t) ch);
            for (int k = 0; k < upN; ++k)
            {
                const int idx = juce::jmin (n - 1, k / factor);
                d[k] = driveShape (d[k], gBuf[ch][idx], charAmt);
            }
        }

        os.processSamplesDown (block);

        for (int ch = 0; ch < 2; ++ch)
            std::copy (driveBuf.getReadPointer (ch), driveBuf.getReadPointer (ch) + n, xBuf[ch]);
    }

    // ---- 4. crush (+dither), downsample (+jitter), post-filter
    const float crushBase = crush->load();
    const float dsBase = downsample->load();
    const float jit = jitter->load();
    const float dith = dither->load();
    const bool ditherShared = ditherMode->load() < 0.5f;
    const bool jitterShared = jitterMode->load() < 0.5f;

    for (int i = 0; i < n; ++i)
    {
        const float sharedNoise = rng.nextFloat() - rng.nextFloat();
        const float jr0 = rng.nextFloat() * 2.0f - 1.0f;
        const float jr1 = rng.nextFloat() * 2.0f - 1.0f;

        for (int ch = 0; ch < 2; ++ch)
        {
            float x = xBuf[ch][i];

            // bit-depth reduction
            const float c = clamp01 (crushBase + modOf (1, ch, i));
            if (c > 0.0005f)
            {
                const float bits = 16.0f - c * 15.0f;
                const float half = std::pow (2.0f, bits - 1.0f);
                const float noise = ditherShared ? sharedNoise : (rng.nextFloat() - rng.nextFloat());
                float y = juce::jlimit (-1.0f, 1.0f, x) * half + dith * noise;
                y = std::round (y);
                x = juce::jlimit (-half, half, y) / half;
            }

            // sample-rate reduction (sample & hold) with jitter
            const float d = clamp01 (dsBase + modOf (2, ch, i));
            const float factor = 1.0f + d * d * 99.0f;
            auto& k = clk[ch];

            if (factor < 1.001f && jit < 0.001f)
            {
                k.counter = 0.0f;
                k.period = 1.0f;
                k.held = x;
            }
            else
            {
                k.counter += 1.0f;
                if (k.counter >= k.period)
                {
                    k.counter -= k.period;
                    if (k.counter > 1.0f)
                        k.counter = 0.0f;

                    const float jr = jitterShared ? jr0 : (ch == 0 ? jr0 : jr1);
                    k.period = std::max (1.0f, factor * (1.0f + jit * 0.9f * jr));
                    k.held = x;
                }
                x = k.held;
            }

            if (postF)
                x = processFilter (ch, x, clamp01 (fFreqNorm + modOf (3, ch, i)), clamp01 (fRes + modOf (4, ch, i)));

            xBuf[ch][i] = x;
        }
    }

    // ---- 5. compressor + mix
    const float amt = compAmt->load();
    const bool cOn = compOn->load() > 0.5f && amt > 0.001f;
    const bool phatOn = phat->load() > 0.5f;
    const float thresh = -amt * 30.0f;
    const float ratio = 1.0f + amt * 7.0f;
    const float makeup = -thresh * (1.0f - 1.0f / ratio) * 0.5f + (phatOn ? 2.0f : 0.0f);
    const float attMs = phatOn ? 12.0f : 4.0f;
    const float relMs = phatOn ? 120.0f : 80.0f;
    const float att = std::exp (-1.0f / (0.001f * attMs * (float) sr));
    const float rel = std::exp (-1.0f / (0.001f * relMs * (float) sr));

    const float wetG = wetOn->load() > 0.5f ? juce::Decibels::decibelsToGain (wetLevel->load()) : 0.0f;
    const float dryG = dryOn->load() > 0.5f ? juce::Decibels::decibelsToGain (dryLevel->load()) : 0.0f;
    const float outG = juce::Decibels::decibelsToGain (outGain->load());

    for (int i = 0; i < n; ++i)
    {
        float l = xBuf[0][i];
        float r = xBuf[1][i];

        if (cOn)
        {
            const float lvl = std::max (std::abs (l), std::abs (r));
            compEnv = lvl > compEnv ? att * compEnv + (1.0f - att) * lvl
                                    : rel * compEnv + (1.0f - rel) * lvl;

            const float envDb = juce::Decibels::gainToDecibels (compEnv, -100.0f);
            const float over = envDb - thresh;
            const float grDb = over > 0.0f ? over * (1.0f - 1.0f / ratio) : 0.0f;
            const float gain = juce::Decibels::decibelsToGain (makeup - grDb);
            l *= gain;
            r *= gain;

            if (phatOn)
            {
                const float norm = 1.0f / std::tanh (1.5f);
                l = std::tanh (l * 1.5f) * norm;
                r = std::tanh (r * 1.5f) * norm;
            }
        }

        const int di = (dryW + i - currentLatency + kRing) & (kRing - 1);
        io[0][i] = (l * wetG + dryRing[0][di] * dryG) * outG;
        io[1][i] = (r * wetG + dryRing[1][di] * dryG) * outG;
    }

    dryW = (dryW + n) & (kRing - 1);
}

//==============================================================================
juce::AudioProcessorEditor* CrushThisAudioProcessor::createEditor()
{
    return new juce::GenericAudioProcessorEditor (*this);
}

void CrushThisAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void CrushThisAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new CrushThisAudioProcessor();
}
