#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
    std::vector<float> resampleTo (const std::vector<float>& in, double from, double to)
    {
        if (std::abs (from - to) < 0.5) return in;

        const double ratio = from / to;
        const int outLen = (int) ((double) in.size() / ratio);
        std::vector<float> padded (in);
        padded.resize (in.size() + 16, 0.f);
        std::vector<float> out ((size_t) juce::jmax (0, outLen));

        juce::LagrangeInterpolator li;
        li.process (ratio, padded.data(), out.data(), outLen);
        return out;
    }

    bool writeWav (const juce::File& f, const juce::AudioBuffer<float>& b, int numSamples, double sr)
    {
        f.getParentDirectory().createDirectory();
        f.deleteFile();

        auto* fos = new juce::FileOutputStream (f);
        if (fos->failedToOpen())
        {
            delete fos;
            return false;
        }

        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (fos, sr, 2, 24, {}, 0));
        if (w == nullptr) return false;

        return w->writeFromAudioSampleBuffer (b, 0, numSamples);
    }
}

// ----------------------------------------------------------------------
juce::AudioProcessorValueTreeState::ParameterLayout LouisChoirVoicesProcessor::createLayout()
{
    using namespace juce;
    std::vector<std::unique_ptr<RangedAudioParameter>> p;

    auto addFloat = [&p] (const char* id, const char* name, float lo, float hi, float step, float def)
    {
        p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { id, 1 }, name,
                                                            NormalisableRange<float> (lo, hi, step), def));
    };

    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { "key", 1 }, "Tonalidad",
                 StringArray { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }, 0));
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { "scale", 1 }, "Escala",
                 StringArray { "Mayor", "Menor", "Pentatonica mayor", "Pentatonica menor" }, 0));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { "autoKey", 1 }, "Detectar tonalidad", true));

    addFloat ("tune",       "Afinacion",     0.f, 100.f, 1.f, 60.f);
    addFloat ("human",      "Humanizacion",  0.f, 100.f, 1.f, 50.f);
    addFloat ("reverbMix",  "Reverb",        0.f, 100.f, 1.f, 30.f);
    addFloat ("reverbRoom", "Sala",          0.f, 100.f, 1.f, 70.f);
    addFloat ("gain",       "Volumen",     -24.f,   6.f, 0.1f, 0.f);

    for (int i = 0; i < 8; ++i)
        p.push_back (std::make_unique<AudioParameterBool> (ParameterID { "voice" + String (i + 1), 1 },
                                                           "Voz " + String (i + 1), true));

    return { p.begin(), p.end() };
}

LouisChoirVoicesProcessor::LouisChoirVoicesProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", createLayout()),
      genThread (*this)
{
    pKey        = apvts.getRawParameterValue ("key");
    pScale      = apvts.getRawParameterValue ("scale");
    pAuto       = apvts.getRawParameterValue ("autoKey");
    pTune       = apvts.getRawParameterValue ("tune");
    pHuman      = apvts.getRawParameterValue ("human");
    pReverbMix  = apvts.getRawParameterValue ("reverbMix");
    pReverbRoom = apvts.getRawParameterValue ("reverbRoom");
    pGain       = apvts.getRawParameterValue ("gain");
    for (int i = 0; i < 8; ++i)
        pVoice[(size_t) i] = apvts.getRawParameterValue ("voice" + juce::String (i + 1));
}

LouisChoirVoicesProcessor::~LouisChoirVoicesProcessor()
{
    genThread.stopThread (15000);
}

void LouisChoirVoicesProcessor::GenThread::run()
{
    owner.runGeneration (*this);
}

// ----------------------------------------------------------------------
void LouisChoirVoicesProcessor::prepareToPlay (double sampleRate, int)
{
    const bool changed = std::abs (sampleRate - sampleRateHz.load()) > 1.0;
    sampleRateHz = sampleRate;
    reverb.setSampleRate (sampleRate);
    reverb.reset();
    playing = false;
    playPos = 0;

    if (changed && hasSource())
        startGeneration();
}

bool LouisChoirVoicesProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

juce::Reverb::Parameters LouisChoirVoicesProcessor::makeReverbParams() const
{
    juce::Reverb::Parameters rp;
    rp.roomSize   = pReverbRoom->load() * 0.01f;
    rp.damping    = 0.5f;
    rp.wetLevel   = pReverbMix->load() * 0.01f * 0.35f;
    rp.dryLevel   = 0.5f;
    rp.width      = 1.0f;
    rp.freezeMode = 0.f;
    return rp;
}

// ----------------------------------------------------------------------
void LouisChoirVoicesProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;

    const int num = buffer.getNumSamples();
    buffer.clear();
    if (buffer.getNumChannels() < 2) return;

    // cualquier nota MIDI arranca las voces desde el principio
    for (const auto meta : midi)
        if (meta.getMessage().isNoteOn())
        {
            playPos = 0;
            playing = true;
        }

    if (requestPlay.exchange (false)) { playPos = 0; playing = true; }
    if (requestStop.exchange (false)) playing = false;

    auto* L = buffer.getWritePointer (0);
    auto* R = buffer.getWritePointer (1);

    if (playing.load())
    {
        std::shared_ptr<const StemSet> set;
        {
            const juce::SpinLock::ScopedLockType sl (stemLock);
            set = stems;
        }

        if (set != nullptr && std::abs (set->sampleRate - sampleRateHz.load()) < 1.0)
        {
            const int pos = playPos.load();
            const int n = juce::jmin (num, set->length - pos);

            if (n > 0)
                for (size_t i = 0; i < 8; ++i)
                {
                    if (! set->present[i]) continue;
                    const float* sl = set->stems[i].getReadPointer (0) + pos;
                    const float* sr = set->stems[i].getReadPointer (1) + pos;
                    for (int s = 0; s < n; ++s) { L[s] += sl[s]; R[s] += sr[s]; }
                }

            playPos = pos + num;
            if (pos + num >= set->length) playing = false;
        }
        else
        {
            playing = false;
        }
    }

    const float g = juce::Decibels::decibelsToGain (pGain->load());
    for (int i = 0; i < num; ++i)
    {
        L[i] *= g;
        R[i] *= g;
    }

    reverb.setParameters (makeReverbParams());
    reverb.processStereo (L, R, num);

    for (int i = 0; i < num; ++i)
    {
        L[i] = juce::jlimit (-1.f, 1.f, L[i]);
        R[i] = juce::jlimit (-1.f, 1.f, R[i]);
    }
}

// ----------------------------------------------------------------------
void LouisChoirVoicesProcessor::setStatus (const juce::String& s, bool isBusy)
{
    {
        const juce::ScopedLock sl (dataLock);
        statusText = s;
    }
    busy = isBusy;
}

void LouisChoirVoicesProcessor::setDetectedKey (int k, int s)
{
    detKey = k;
    detScale = s;
    detFlag = true;
}

bool LouisChoirVoicesProcessor::takeDetectedKey (int& key, int& scale)
{
    if (! detFlag.exchange (false)) return false;
    key = detKey.load();
    scale = detScale.load();
    return true;
}

bool LouisChoirVoicesProcessor::hasSource() const
{
    const juce::ScopedLock sl (dataLock);
    return ! sourceMono.empty();
}

juce::String LouisChoirVoicesProcessor::getStatusText() const
{
    const juce::ScopedLock sl (dataLock);
    return statusText;
}

std::vector<float> LouisChoirVoicesProcessor::getPeaks() const
{
    const juce::ScopedLock sl (dataLock);
    return peaks;
}

juce::File LouisChoirVoicesProcessor::getOutputFile (int index) const
{
    const juce::ScopedLock sl (dataLock);
    if (index < 0 || index >= 9) return {};
    return outFiles[(size_t) index];
}

juce::File LouisChoirVoicesProcessor::getOutputFolder() const
{
    juce::String name;
    {
        const juce::ScopedLock sl (dataLock);
        name = sourceName;
    }
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
               .getChildFile ("Louis Choir Voices")
               .getChildFile (juce::File::createLegalFileName (name));
}

float LouisChoirVoicesProcessor::getPlayhead() const
{
    const int len = stemLength.load();
    if (len <= 0) return 0.f;
    return juce::jlimit (0.f, 1.f, (float) playPos.load() / (float) len);
}

// ----------------------------------------------------------------------
bool LouisChoirVoicesProcessor::loadFile (const juce::File& file)
{
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();

    std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (file));
    if (reader == nullptr || reader->lengthInSamples <= 0)
    {
        setStatus (juce::String::fromUTF8 ("No pude leer ese archivo. Prueba con un WAV."), false);
        return false;
    }

    const juce::int64 maxLen = (juce::int64) (reader->sampleRate * 300.0);   // maximo 5 minutos
    const int len = (int) juce::jmin (reader->lengthInSamples, maxLen);
    const int nch = (int) juce::jmax (1u, reader->numChannels);

    juce::AudioBuffer<float> buf (nch, len);
    reader->read (&buf, 0, len, 0, true, true);

    std::vector<float> mono ((size_t) len, 0.f);
    for (int c = 0; c < nch; ++c)
    {
        const float* p = buf.getReadPointer (c);
        for (int i = 0; i < len; ++i) mono[(size_t) i] += p[i] / (float) nch;
    }

    constexpr int numPeaks = 800;
    std::vector<float> pk ((size_t) numPeaks, 0.f);
    float maxPk = 1e-6f;
    for (int b = 0; b < numPeaks; ++b)
    {
        const int a0 = (int) ((juce::int64) len * b / numPeaks);
        const int a1 = juce::jmax (a0 + 1, (int) ((juce::int64) len * (b + 1) / numPeaks));
        float m = 0.f;
        for (int i = a0; i < a1 && i < len; ++i) m = juce::jmax (m, std::abs (mono[(size_t) i]));
        pk[(size_t) b] = m;
        maxPk = juce::jmax (maxPk, m);
    }
    for (auto& v : pk) v /= maxPk;

    {
        const juce::ScopedLock sl (dataLock);
        sourceMono = std::move (mono);
        sourceSr = reader->sampleRate;
        sourceName = file.getFileNameWithoutExtension();
        peaks = std::move (pk);
        for (auto& f : outFiles) f = juce::File();
    }

    apvts.state.setProperty ("sourcePath", file.getFullPathName(), nullptr);
    startGeneration();
    return true;
}

void LouisChoirVoicesProcessor::startGeneration()
{
    genThread.stopThread (15000);
    setStatus (juce::String::fromUTF8 ("Preparando..."), true);
    genThread.startThread();
}

// ----------------------------------------------------------------------
void LouisChoirVoicesProcessor::runGeneration (juce::Thread& th)
{
    std::vector<float> src;
    double srcSr = 44100.0;
    juce::String name;
    {
        const juce::ScopedLock sl (dataLock);
        src = sourceMono;
        srcSr = sourceSr;
        name = sourceName;
    }

    if (src.size() < 4096)
    {
        setStatus (juce::String::fromUTF8 ("El audio es demasiado corto."), false);
        return;
    }

    const double sr = sampleRateHz.load();
    setStatus (juce::String::fromUTF8 ("Analizando tu voz..."), true);

    std::vector<float> x = resampleTo (src, srcSr, sr);

    float peak = 0.f;
    for (auto v : x) peak = juce::jmax (peak, std::abs (v));
    if (peak < 1e-4f)
    {
        setStatus (juce::String::fromUTF8 ("El audio esta en silencio."), false);
        return;
    }
    for (auto& v : x) v *= 0.8f / peak;
    const double rmsSrc = VoiceEngine::rmsOf (x);

    const auto pt = VoiceEngine::trackPitch (x, sr);
    if (th.threadShouldExit()) return;

    if (VoiceEngine::countVoiced (pt) < 20)
    {
        setStatus (juce::String::fromUTF8 ("No detecte una voz con tono (canta o tararea una melodia)."), false);
        return;
    }

    int key = juce::roundToInt (pKey->load());
    int scaleIdx = juce::roundToInt (pScale->load());
    if (pAuto->load() > 0.5f)
    {
        int k = key, s = scaleIdx;
        if (VoiceEngine::detectKey (pt, k, s))
        {
            key = k;
            scaleIdx = s;
            setDetectedKey (k, s);
        }
    }

    const auto notes = VoiceEngine::buildAllowedNotes (key, VoiceEngine::scaleIntervals (scaleIdx));
    const auto an = VoiceEngine::analyse (pt, notes);

    std::vector<int> marks, periods;
    VoiceEngine::findMarks (x, pt, marks, periods);
    if (marks.size() < 4)
    {
        setStatus (juce::String::fromUTF8 ("No pude analizar el audio."), false);
        return;
    }

    setStatus (juce::String::fromUTF8 ("Generando voces..."), true);

    const float tune = pTune->load() * 0.01f;
    const float human = pHuman->load() * 0.01f;
    const int n = (int) x.size();
    const int len = n + (int) (0.05 * sr) + 4096;

    auto set = std::make_shared<StemSet>();
    set->sampleRate = sr;
    set->length = len;

    juce::AudioBuffer<float> sumDry (2, len);
    sumDry.clear();

    int count = 0;
    for (int i = 0; i < 8; ++i)
    {
        if (pVoice[(size_t) i]->load() < 0.5f) continue;
        if (th.threadShouldExit()) return;

        const auto& def = VoiceEngine::voiceDefs[i];
        const auto settings = VoiceEngine::makeSettings (def, i, tune, human, sr);
        auto mono = VoiceEngine::renderVoice (x, pt, an, notes, marks, periods, settings, len);

        // igualar el volumen con el de la grabacion
        const double r = VoiceEngine::rmsOf (mono);
        const float g = (float) juce::jlimit (0.3, 4.0, rmsSrc / juce::jmax (1e-6, r)) * def.gain;
        const float ang = (def.pan + 1.f) * juce::MathConstants<float>::pi * 0.25f;
        const float gl = std::cos (ang) * 1.4142f, gr = std::sin (ang) * 1.4142f;

        auto& st = set->stems[(size_t) i];
        st.setSize (2, len);
        float* l = st.getWritePointer (0);
        float* rr = st.getWritePointer (1);
        for (int s = 0; s < len; ++s)
        {
            l[s] = mono[(size_t) s] * g * gl;
            rr[s] = mono[(size_t) s] * g * gr;
        }

        sumDry.addFrom (0, 0, st, 0, 0, len);
        sumDry.addFrom (1, 0, st, 1, 0, len);
        set->present[(size_t) i] = true;
        ++count;
    }

    if (count == 0)
    {
        setStatus (juce::String::fromUTF8 ("Activa al menos una voz."), false);
        return;
    }

    // evitar saturacion
    const float sumPeak = juce::jmax (sumDry.getMagnitude (0, 0, len), sumDry.getMagnitude (1, 0, len));
    const float norm = sumPeak > 0.7f ? 0.7f / sumPeak : 1.f;
    sumDry.applyGain (norm);
    for (size_t i = 0; i < 8; ++i)
        if (set->present[i]) set->stems[i].applyGain (norm);

    // mezcla con reverb (para el WAV "Mezcla")
    const int tail = (int) (2.5 * sr);
    const int total = len + tail;
    juce::AudioBuffer<float> mix (2, total);
    mix.clear();
    mix.copyFrom (0, 0, sumDry, 0, 0, len);
    mix.copyFrom (1, 0, sumDry, 1, 0, len);

    {
        juce::Reverb rv;
        rv.setSampleRate (sr);
        rv.setParameters (makeReverbParams());
        float* ml = mix.getWritePointer (0);
        float* mr = mix.getWritePointer (1);
        for (int pos = 0; pos < total; pos += 512)
            rv.processStereo (ml + pos, mr + pos, juce::jmin (512, total - pos));
    }
    const float mixPeak = juce::jmax (mix.getMagnitude (0, 0, total), mix.getMagnitude (1, 0, total));
    if (mixPeak > 0.98f) mix.applyGain (0.98f / mixPeak);

    if (th.threadShouldExit()) return;
    setStatus (juce::String::fromUTF8 ("Guardando los WAV..."), true);

    const auto folder = getOutputFolder();
    std::array<juce::File, 9> files;
    bool allOk = true;

    for (int i = 0; i < 8; ++i)
    {
        if (! set->present[(size_t) i]) continue;
        files[(size_t) i] = folder.getChildFile (juce::String (i + 1) + " " + VoiceEngine::voiceDefs[i].name + ".wav");
        allOk = writeWav (files[(size_t) i], set->stems[(size_t) i], len, sr) && allOk;
    }
    files[8] = folder.getChildFile ("Mezcla.wav");
    allOk = writeWav (files[8], mix, total, sr) && allOk;

    {
        const juce::SpinLock::ScopedLockType sl (stemLock);
        stems = set;
    }
    stemLength = len;
    {
        const juce::ScopedLock sl (dataLock);
        outFiles = files;
    }

    if (allOk)
        setStatus (juce::String ("Listo: ") + juce::String (count) + juce::String (" voces. Arrastra cada WAV a FL Studio o pulsa Reproducir."), false);
    else
        setStatus (juce::String::fromUTF8 ("Voces listas, pero no pude guardar algun WAV en Documentos."), false);
}

// ----------------------------------------------------------------------
juce::AudioProcessorEditor* LouisChoirVoicesProcessor::createEditor()
{
    return new LouisChoirVoicesEditor (*this);
}

void LouisChoirVoicesProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    std::unique_ptr<juce::XmlElement> xml (state.createXml());
    copyXmlToBinary (*xml, destData);
}

void LouisChoirVoicesProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml (getXmlFromBinary (data, sizeInBytes));
    if (xml != nullptr && xml->hasTagName (apvts.state.getType()))
    {
        apvts.replaceState (juce::ValueTree::fromXml (*xml));

        const auto path = apvts.state.getProperty ("sourcePath").toString();
        if (path.isNotEmpty())
        {
            const juce::File f (path);
            if (f.existsAsFile()) loadFile (f);
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new LouisChoirVoicesProcessor();
}
