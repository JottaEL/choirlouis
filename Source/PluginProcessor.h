#pragma once

#include <juce_audio_utils/juce_audio_utils.h>
#include <array>
#include <atomic>
#include <memory>
#include <vector>
#include "VoiceEngine.h"

class LouisChoirVoicesProcessor : public juce::AudioProcessor
{
public:
    LouisChoirVoicesProcessor();
    ~LouisChoirVoicesProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Louis Choir Voices"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 4.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // ---- usado por la interfaz ----
    bool loadFile (const juce::File& file);
    void startGeneration();
    bool hasSource() const;
    bool isBusy() const { return busy.load(); }
    juce::String getStatusText() const;
    std::vector<float> getPeaks() const;
    juce::File getOutputFile (int index) const;   // 0..7 voces, 8 mezcla
    juce::File getOutputFolder() const;
    float getPlayhead() const;
    bool isPlaying() const { return playing.load(); }
    bool takeDetectedKey (int& key, int& scale);

    std::atomic<bool> requestPlay { false }, requestStop { false };
    juce::AudioProcessorValueTreeState apvts;

private:
    struct StemSet
    {
        double sampleRate = 44100.0;
        int length = 0;
        std::array<bool, 8> present {};
        std::array<juce::AudioBuffer<float>, 8> stems;
    };

    class GenThread : public juce::Thread
    {
    public:
        explicit GenThread (LouisChoirVoicesProcessor& o) : juce::Thread ("LouisChoirGen"), owner (o) {}
        void run() override;
    private:
        LouisChoirVoicesProcessor& owner;
    };

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void runGeneration (juce::Thread& th);
    void setStatus (const juce::String& s, bool isBusy);
    void setDetectedKey (int k, int s);
    juce::Reverb::Parameters makeReverbParams() const;

    std::atomic<float> *pKey = nullptr, *pScale = nullptr, *pAuto = nullptr, *pTune = nullptr,
                       *pHuman = nullptr, *pReverbMix = nullptr, *pReverbRoom = nullptr, *pGain = nullptr;
    std::array<std::atomic<float>*, 8> pVoice {};

    // datos de origen
    mutable juce::CriticalSection dataLock;
    std::vector<float> sourceMono;
    double sourceSr = 44100.0;
    juce::String sourceName { "grabacion" };
    std::vector<float> peaks;
    juce::String statusText { "Arrastra aqui tu grabacion (WAV)" };
    std::array<juce::File, 9> outFiles;

    // voces generadas (se leen desde el hilo de audio)
    juce::SpinLock stemLock;
    std::shared_ptr<const StemSet> stems;

    std::atomic<double> sampleRateHz { 44100.0 };
    std::atomic<bool> busy { false }, playing { false };
    std::atomic<int> playPos { 0 }, stemLength { 0 };
    std::atomic<int> detKey { 0 }, detScale { 0 };
    std::atomic<bool> detFlag { false };

    juce::Reverb reverb;
    GenThread genThread;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LouisChoirVoicesProcessor)
};
