// Demo Synth: an eight-voice synth with one oscillator, a low-pass filter and a window that shows what it plays.
// Everything worth changing is in Sound.h.

#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>

#include <atomic>
#include <cmath>

#include "Sound.h"

namespace {

const char* waveName(Wave w) {
    switch (w) {
        case Wave::sine: return "sine";
        case Wave::triangle: return "triangle";
        case Wave::saw: return "saw";
        case Wave::square: return "square";
    }
    return "";
}

// One cycle of the wave, phase 0..1, in -1..1.
float waveAt(Wave w, double phase) {
    switch (w) {
        case Wave::sine: return static_cast<float>(std::sin(phase * juce::MathConstants<double>::twoPi));
        case Wave::triangle: return static_cast<float>(1.0 - 4.0 * std::abs(phase - 0.5));
        case Wave::saw: return static_cast<float>(2.0 * phase - 1.0);
        case Wave::square: return phase < 0.5 ? 1.0f : -1.0f;
    }
    return 0.0f;
}

struct Sound : juce::SynthesiserSound {
    bool appliesToNote(int) override { return true; }
    bool appliesToChannel(int) override { return true; }
};

struct Voice : juce::SynthesiserVoice {
    bool canPlaySound(juce::SynthesiserSound* s) override { return dynamic_cast<Sound*>(s) != nullptr; }

    void startNote(int note, float velocity, juce::SynthesiserSound*, int) override {
        step = juce::MidiMessage::getMidiNoteInHertz(note) / getSampleRate();
        gain = 0.25f * velocity;
        env.setSampleRate(getSampleRate());
        env.setParameters({0.005f, 0.1f, 0.8f, kRelease});
        env.noteOn();
    }
    void stopNote(float, bool allowTailOff) override {
        if (allowTailOff) env.noteOff();
        else { env.reset(); clearCurrentNote(); }
    }
    void pitchWheelMoved(int) override {}
    void controllerMoved(int, int) override {}

    void renderNextBlock(juce::AudioBuffer<float>& out, int start, int count) override {
        if (!isVoiceActive()) return;
        for (int i = start; i < start + count; ++i) {
            const float v = waveAt(kWave, phase) * gain * env.getNextSample();
            for (int c = 0; c < out.getNumChannels(); ++c) out.addSample(c, i, v);
            phase += step;
            if (phase >= 1.0) phase -= 1.0;
        }
        if (!env.isActive()) clearCurrentNote();
    }

    double phase = 0, step = 0;
    float gain = 0;
    juce::ADSR env;
};

class DemoSynth : public juce::AudioProcessor {
public:
    DemoSynth()
        : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
          params(*this, nullptr, "params",
                 {std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"cutoff", 1}, "Cutoff",
                      juce::NormalisableRange<float>(200.0f, 18000.0f, 0.0f, 0.3f), 6000.0f,
                      juce::AudioParameterFloatAttributes().withStringFromValueFunction(
                          [](float v, int) { return juce::String(juce::roundToInt(v)); }))}) {
        for (int i = 0; i < 8; ++i) synth.addVoice(new Voice);
        synth.addSound(new Sound);
    }

    const juce::String getName() const override { return "Demo Synth"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return kRelease; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    bool isBusesLayoutSupported(const BusesLayout& l) const override {
        return l.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
    }

    void prepareToPlay(double rate, int block) override {
        synth.setCurrentPlaybackSampleRate(rate);
        filter.prepare({rate, static_cast<juce::uint32>(block), 2});
        filter.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
    }
    void releaseResources() override {}

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override {
        juce::ScopedNoDenormals noDenormals;
        buffer.clear();
        for (const auto m : midi)
            if (m.getMessage().isNoteOn()) notes.fetch_add(1, std::memory_order_relaxed);
        synth.renderNextBlock(buffer, midi, 0, buffer.getNumSamples());
        filter.setCutoffFrequency(params.getRawParameterValue("cutoff")->load());
        juce::dsp::AudioBlock<float> block(buffer);
        filter.process(juce::dsp::ProcessContextReplacing<float>(block));
        level.store(buffer.getMagnitude(0, buffer.getNumSamples()), std::memory_order_relaxed);
    }

    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;

    void getStateInformation(juce::MemoryBlock& out) override {
        if (auto xml = params.copyState().createXml()) copyXmlToBinary(*xml, out);
    }
    void setStateInformation(const void* data, int size) override {
        if (auto xml = getXmlFromBinary(data, size)) params.replaceState(juce::ValueTree::fromXml(*xml));
    }

    juce::AudioProcessorValueTreeState params;
    std::atomic<float> level{0.0f};
    std::atomic<int> notes{0};

private:
    juce::Synthesiser synth;
    juce::dsp::StateVariableTPTFilter<float> filter;
};

class Editor : public juce::AudioProcessorEditor, private juce::Timer {
public:
    explicit Editor(DemoSynth& p) : AudioProcessorEditor(p), synth(p) {
        cutoff.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        cutoff.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 90, 22);
        cutoff.setColour(juce::Slider::rotarySliderFillColourId, juce::Colour(kColour));
        cutoff.setTextValueSuffix(" Hz");
        addAndMakeVisible(cutoff);
        attach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(p.params, "cutoff", cutoff);
        setSize(520, 320);
        startTimerHz(30);
    }

    void paint(juce::Graphics& g) override {
        const juce::Colour colour(kColour);
        g.fillAll(juce::Colour(0xff15171c));
        auto r = getLocalBounds().reduced(24);
        g.setColour(colour);
        g.setFont(juce::FontOptions(30.0f, juce::Font::bold));
        g.drawText("Demo Synth", r.removeFromTop(40), juce::Justification::left);
        g.setColour(juce::Colours::white.withAlpha(0.7f));
        g.setFont(juce::FontOptions(18.0f));
        g.drawText(juce::String("wave: ") + waveName(kWave), r.removeFromTop(28), juce::Justification::left);

        // One cycle of the wave, swelling with the level.
        auto box = r.removeFromLeft(300).reduced(0, 16).toFloat();
        g.setColour(juce::Colours::white.withAlpha(0.06f));
        g.fillRoundedRectangle(box, 8.0f);
        juce::Path path;
        const float amp = 0.25f + 0.75f * juce::jlimit(0.0f, 1.0f, shown * 3.0f);
        for (int i = 0; i <= 200; ++i) {
            const double ph = i / 200.0;
            const float x = box.getX() + 12 + static_cast<float>(ph) * (box.getWidth() - 24);
            const float y = box.getCentreY() - waveAt(kWave, ph) * amp * (box.getHeight() * 0.4f);
            if (i == 0) path.startNewSubPath(x, y);
            else path.lineTo(x, y);
        }
        g.setColour(colour);
        g.strokePath(path, juce::PathStrokeType(3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    void resized() override { cutoff.setBounds(getWidth() - 24 - 160, 96, 160, 180); }

private:
    void timerCallback() override {
        shown = std::max(synth.level.load(), shown * 0.85f);
        repaint();
    }

    DemoSynth& synth;
    juce::Slider cutoff;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attach;
    float shown = 0.0f;
};

juce::AudioProcessorEditor* DemoSynth::createEditor() { return new Editor(*this); }

}   // namespace

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new DemoSynth(); }
