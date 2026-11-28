#pragma once

#include "PluginProcessor.h"
#include <array>
#include <memory>

struct LouisLookAndFeel : public juce::LookAndFeel_V4
{
    LouisLookAndFeel()
    {
        const auto accent = juce::Colour (0xff7fd4ff);
        setColour (juce::Slider::rotarySliderFillColourId, accent);
        setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff2b3140));
        setColour (juce::Slider::thumbColourId, juce::Colours::white);
        setColour (juce::Slider::textBoxTextColourId, juce::Colours::white);
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::Label::textColourId, juce::Colour (0xffb8c2d6));
        setColour (juce::ComboBox::backgroundColourId, juce::Colour (0xff1c2230));
        setColour (juce::ComboBox::textColourId, juce::Colours::white);
        setColour (juce::ComboBox::outlineColourId, accent);
        setColour (juce::ComboBox::arrowColourId, accent);
        setColour (juce::ToggleButton::textColourId, juce::Colours::white);
        setColour (juce::ToggleButton::tickColourId, accent);
        setColour (juce::TextButton::buttonColourId, juce::Colour (0xff1c2a3a));
        setColour (juce::TextButton::textColourOffId, juce::Colours::white);
    }
};

// Cuadro que se puede arrastrar hacia FL Studio (arrastra el WAV de esa voz)
class VoiceChip : public juce::Component
{
public:
    VoiceChip (LouisChoirVoicesProcessor& p, int idx, const juce::String& t)
        : proc (p), index (idx), title (t) {}

    void paint (juce::Graphics& g) override
    {
        const bool ready = proc.getOutputFile (index).existsAsFile();
        const auto accent = juce::Colour (0xff7fd4ff);
        auto r = getLocalBounds().toFloat().reduced (2.f);

        g.setColour (ready ? juce::Colour (0xff1c2a3a) : juce::Colour (0xff161a23));
        g.fillRoundedRectangle (r, 8.f);
        g.setColour (ready ? accent : juce::Colour (0xff3a4254));
        g.drawRoundedRectangle (r, 8.f, 1.2f);

        g.setColour (ready ? juce::Colours::white : juce::Colour (0xff6b7488));
        g.setFont (juce::Font (juce::FontOptions (12.0f)));
        g.drawText (title, getLocalBounds().removeFromTop (getHeight() / 2), juce::Justification::centred);
        g.setColour (ready ? accent : juce::Colour (0xff4a5266));
        g.drawText (ready ? juce::String::fromUTF8 ("arrastrar WAV") : juce::String ("---"),
                    getLocalBounds().removeFromBottom (getHeight() / 2), juce::Justification::centred);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        const auto file = proc.getOutputFile (index);
        if (e.getDistanceFromDragStart() > 8 && file.existsAsFile())
            juce::DragAndDropContainer::performExternalDragDropOfFiles (juce::StringArray (file.getFullPathName()),
                                                                        false, this);
    }

private:
    LouisChoirVoicesProcessor& proc;
    int index;
    juce::String title;
};

class LouisChoirVoicesEditor : public juce::AudioProcessorEditor,
                               public juce::FileDragAndDropTarget,
                               private juce::Timer
{
public:
    explicit LouisChoirVoicesEditor (LouisChoirVoicesProcessor&);
    ~LouisChoirVoicesEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { dropActive = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override { dropActive = false; repaint(); }

private:
    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ComboAttachment  = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;

    struct Knob
    {
        juce::Slider slider;
        juce::Label label;
        std::unique_ptr<SliderAttachment> attachment;   // se destruye antes que el slider
    };

    void timerCallback() override;
    void setChoiceParam (const char* id, int index);

    LouisChoirVoicesProcessor& proc;
    LouisLookAndFeel laf;

    juce::TextButton loadBtn { "Cargar archivo..." }, regenBtn { "Regenerar" }, playBtn { "Reproducir" },
                     stopBtn { "Parar" }, folderBtn { "Abrir carpeta" };
    juce::Label statusLabel;
    juce::ComboBox keyBox, scaleBox;
    juce::ToggleButton autoToggle { "Detectar tonalidad" };
    std::array<Knob, 5> knobs;
    std::array<juce::ToggleButton, 8> voiceToggles;
    std::array<std::unique_ptr<VoiceChip>, 9> chips;

    std::unique_ptr<ComboAttachment> keyAtt, scaleAtt;
    std::unique_ptr<ButtonAttachment> autoAtt;
    std::array<std::unique_ptr<ButtonAttachment>, 8> voiceAtts;

    std::unique_ptr<juce::FileChooser> chooser;
    juce::Rectangle<int> dropArea;
    bool dropActive = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LouisChoirVoicesEditor)
};
