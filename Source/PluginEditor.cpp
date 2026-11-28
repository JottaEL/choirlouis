#include "PluginEditor.h"

namespace
{
    const juce::Colour accent (0xff7fd4ff);

    struct KnobDef { const char* id; const char* text; const char* suffix; };

    const KnobDef knobDefs[5] =
    {
        { "tune",       "Afinación",    " %"  },
        { "human",      "Humanización", " %"  },
        { "reverbMix",  "Reverb",       " %"  },
        { "reverbRoom", "Sala",         " %"  },
        { "gain",       "Volumen",      " dB" }
    };
}

LouisChoirVoicesEditor::LouisChoirVoicesEditor (LouisChoirVoicesProcessor& p)
    : AudioProcessorEditor (&p), proc (p)
{
    setLookAndFeel (&laf);

    // ---- botones ----
    for (auto* b : { &loadBtn, &regenBtn, &playBtn, &stopBtn, &folderBtn })
        addAndMakeVisible (*b);

    loadBtn.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> (juce::String::fromUTF8 ("Elige tu grabación"),
                                                       juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc)
                              {
                                  const auto f = fc.getResult();
                                  if (f.existsAsFile()) proc.loadFile (f);
                              });
    };
    regenBtn.onClick  = [this] { if (proc.hasSource()) proc.startGeneration(); };
    playBtn.onClick   = [this] { proc.requestPlay = true; };
    stopBtn.onClick   = [this] { proc.requestStop = true; };
    folderBtn.onClick = [this]
    {
        const auto folder = proc.getOutputFolder();
        if (folder.isDirectory()) folder.revealToUser();
    };

    statusLabel.setJustificationType (juce::Justification::centredLeft);
    statusLabel.setColour (juce::Label::textColourId, juce::Colour (0xffb8c2d6));
    addAndMakeVisible (statusLabel);

    // ---- tonalidad / escala ----
    keyBox.addItemList (juce::StringArray { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }, 1);
    scaleBox.addItemList (juce::StringArray { "Mayor", "Menor", juce::String::fromUTF8 ("Pentatónica mayor"),
                                              juce::String::fromUTF8 ("Pentatónica menor") }, 1);
    addAndMakeVisible (keyBox);
    addAndMakeVisible (scaleBox);
    addAndMakeVisible (autoToggle);
    keyAtt   = std::make_unique<ComboAttachment> (proc.apvts, "key", keyBox);
    scaleAtt = std::make_unique<ComboAttachment> (proc.apvts, "scale", scaleBox);
    autoAtt  = std::make_unique<ButtonAttachment> (proc.apvts, "autoKey", autoToggle);

    // ---- perillas ----
    for (size_t i = 0; i < knobs.size(); ++i)
    {
        auto& k = knobs[i];
        const auto& d = knobDefs[i];

        k.slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        k.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 80, 16);
        k.slider.setTextValueSuffix (d.suffix);
        addAndMakeVisible (k.slider);

        k.label.setText (juce::String::fromUTF8 (d.text), juce::dontSendNotification);
        k.label.setJustificationType (juce::Justification::centred);
        addAndMakeVisible (k.label);

        k.attachment = std::make_unique<SliderAttachment> (proc.apvts, d.id, k.slider);
    }

    // ---- voces ----
    for (size_t i = 0; i < 9; ++i)
    {
        const juce::String title = i < 8 ? juce::String (VoiceEngine::voiceDefs[i].name) : juce::String ("Mezcla");
        chips[i] = std::make_unique<VoiceChip> (proc, (int) i, title);
        addAndMakeVisible (*chips[i]);

        if (i < 8)
        {
            voiceToggles[i].setButtonText (title);
            addAndMakeVisible (voiceToggles[i]);
            voiceAtts[i] = std::make_unique<ButtonAttachment> (proc.apvts, "voice" + juce::String ((int) i + 1),
                                                               voiceToggles[i]);
        }
    }

    setSize (820, 560);
    startTimerHz (10);
}

LouisChoirVoicesEditor::~LouisChoirVoicesEditor()
{
    stopTimer();
    setLookAndFeel (nullptr);
}

void LouisChoirVoicesEditor::setChoiceParam (const char* id, int index)
{
    if (auto* prm = proc.apvts.getParameter (id))
        prm->setValueNotifyingHost (prm->convertTo0to1 ((float) index));
}

void LouisChoirVoicesEditor::timerCallback()
{
    int k = 0, s = 0;
    if (proc.takeDetectedKey (k, s))
    {
        setChoiceParam ("key", k);
        setChoiceParam ("scale", s);
    }

    statusLabel.setText (proc.getStatusText(), juce::dontSendNotification);
    regenBtn.setEnabled (! proc.isBusy());
    for (auto& c : chips) c->repaint();
    repaint (dropArea);
}

bool LouisChoirVoicesEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    return files.size() > 0;
}

void LouisChoirVoicesEditor::filesDropped (const juce::StringArray& files, int, int)
{
    dropActive = false;
    if (files.size() > 0)
        proc.loadFile (juce::File (files[0]));
    repaint();
}

void LouisChoirVoicesEditor::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff10131a));

    g.setColour (accent);
    g.setFont (juce::Font (juce::FontOptions (28.0f, juce::Font::bold)));
    g.drawText ("LOUIS CHOIR  VOICES", 16, 14, 420, 36, juce::Justification::centredLeft);

    g.setFont (juce::Font (juce::FontOptions (12.0f)));
    g.setColour (juce::Colour (0xff8a95ab));
    g.drawText (juce::String::fromUTF8 ("Arrastra tu grabación y el plugin crea las voces del coro por separado"),
                16, 44, 600, 16, juce::Justification::centredLeft);

    // ---- zona de arrastre + forma de onda ----
    auto zone = dropArea.toFloat();
    g.setColour (dropActive ? juce::Colour (0xff1c3a50) : juce::Colour (0xff161a23));
    g.fillRoundedRectangle (zone, 12.f);
    g.setColour (dropActive ? juce::Colours::white : accent.withAlpha (0.6f));
    g.drawRoundedRectangle (zone, 12.f, dropActive ? 2.5f : 1.5f);

    const auto peaks = proc.getPeaks();
    if (peaks.empty())
    {
        g.setColour (juce::Colour (0xff8a95ab));
        g.setFont (juce::Font (juce::FontOptions (17.0f)));
        g.drawText (juce::String::fromUTF8 ("Arrastra aquí tu grabación (WAV)"), dropArea, juce::Justification::centred);
    }
    else
    {
        const int w = dropArea.getWidth() - 16;
        const float midY = (float) dropArea.getCentreY();
        const float halfH = (float) dropArea.getHeight() * 0.42f;
        g.setColour (accent.withAlpha (0.85f));
        for (int x = 0; x < w; ++x)
        {
            const size_t idx = (size_t) ((double) x / (double) w * (double) peaks.size());
            const float h = peaks[juce::jmin (idx, peaks.size() - 1)] * halfH;
            g.drawVerticalLine (dropArea.getX() + 8 + x, midY - h, midY + h + 1.f);
        }

        if (proc.isPlaying())
        {
            g.setColour (juce::Colours::white);
            g.drawVerticalLine (dropArea.getX() + 8 + (int) (proc.getPlayhead() * (float) w),
                                (float) dropArea.getY() + 4.f, (float) dropArea.getBottom() - 4.f);
        }
    }
}

void LouisChoirVoicesEditor::resized()
{
    auto r = getLocalBounds().reduced (16);
    r.removeFromTop (52);

    dropArea = r.removeFromTop (120);
    r.removeFromTop (8);

    auto btnRow = r.removeFromTop (32);
    loadBtn.setBounds   (btnRow.removeFromLeft (150));  btnRow.removeFromLeft (8);
    regenBtn.setBounds  (btnRow.removeFromLeft (110));  btnRow.removeFromLeft (8);
    playBtn.setBounds   (btnRow.removeFromLeft (110));  btnRow.removeFromLeft (8);
    stopBtn.setBounds   (btnRow.removeFromLeft (80));   btnRow.removeFromLeft (8);
    folderBtn.setBounds (btnRow.removeFromLeft (130));

    r.removeFromTop (4);
    statusLabel.setBounds (r.removeFromTop (22));
    r.removeFromTop (6);

    auto settings = r.removeFromTop (120);
    auto left = settings.removeFromLeft (190);
    keyBox.setBounds (left.removeFromTop (28));
    left.removeFromTop (6);
    scaleBox.setBounds (left.removeFromTop (28));
    left.removeFromTop (6);
    autoToggle.setBounds (left.removeFromTop (24));

    const int kw = settings.getWidth() / 5;
    for (size_t i = 0; i < knobs.size(); ++i)
    {
        auto cell = settings.removeFromLeft (kw);
        knobs[i].label.setBounds (cell.removeFromTop (18));
        knobs[i].slider.setBounds (cell.reduced (4));
    }

    r.removeFromTop (6);
    const int cw = r.getWidth() / 9;
    for (size_t i = 0; i < 9; ++i)
    {
        auto cell = r.removeFromLeft (cw);
        if (i < 8) voiceToggles[i].setBounds (cell.removeFromTop (26));
        else       cell.removeFromTop (26);
        chips[i]->setBounds (cell.reduced (2).withHeight (juce::jmin (cell.getHeight() - 4, 80)));
    }
}
