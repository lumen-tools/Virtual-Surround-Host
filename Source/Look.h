// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// How VSH looks: colours, the bundled typeface (the same on Windows and Mac) and all controls.

#pragma once

#include <juce_gui_extra/juce_gui_extra.h>
#include "BinaryData.h"

namespace ui
{
using namespace juce;

const Colour window    (0xff131c26);    // the plugin area
const Colour group     (0xff1a2632);    // the side with the signal path
const Colour field     (0xff253443);    // lists, buttons, text boxes
const Colour separator (0xff2d3e4f);
const Colour label     (0xffeaf2f8);
const Colour secondary (0xff97abbd);
const Colour accent    (0xff4db2ea);    // the signal
const Colour green     (0xff63d6a6);
const Colour yellow    (0xfff3c659);
const Colour red       (0xfff27b69);

// 0 = regular, 1 = medium, 2 = semibold
inline Typeface::Ptr face (int weight)
{
    static const Typeface::Ptr faces[] {
        Typeface::createSystemTypefaceFor (BinaryData::HankenGrotesk_400Regular_ttf, BinaryData::HankenGrotesk_400Regular_ttfSize),
        Typeface::createSystemTypefaceFor (BinaryData::HankenGrotesk_500Medium_ttf, BinaryData::HankenGrotesk_500Medium_ttfSize),
        Typeface::createSystemTypefaceFor (BinaryData::HankenGrotesk_600SemiBold_ttf, BinaryData::HankenGrotesk_600SemiBold_ttfSize) };
    return faces[jlimit (0, 2, weight)];
}
inline Font font (float height, int weight = 0) { return Font (FontOptions (face (weight)).withHeight (height)); }
} // namespace ui

// Toggle buttons marked "switch" are drawn as on/off switches, text buttons marked "link" as plain
// text (value "more": with an arrow that shows whether the part below is open).
class HostLookAndFeel : public juce::LookAndFeel_V4
{
public:
    HostLookAndFeel()
        : LookAndFeel_V4 (LookAndFeel_V4::ColourScheme (0xff131c26, 0xff253443, 0xff1f2d3a, 0xff2d3e4f, 0xffeaf2f8,
                                                        0xff2f6f98, 0xffffffff, 0xff4db2ea, 0xffeaf2f8))
    {
        using namespace juce;
        setColour (TextButton::buttonColourId, ui::field);
        setColour (ComboBox::backgroundColourId, ui::field);
        setColour (ComboBox::outlineColourId, Colours::transparentBlack);
        setColour (TextEditor::backgroundColourId, ui::field);
        setColour (TextEditor::outlineColourId, Colours::transparentBlack);
        setColour (TextEditor::focusedOutlineColourId, ui::accent);
        setColour (ListBox::backgroundColourId, ui::group);
        setColour (ToggleButton::tickColourId, ui::accent);
        setColour (ToggleButton::tickDisabledColourId, ui::secondary);
        setColour (ScrollBar::thumbColourId, Colour (0xff47596b));
        setColour (PopupMenu::backgroundColourId, Colour (0xff1f2d3a));
        setColour (PopupMenu::highlightedBackgroundColourId, Colour (0xff2f6f98));
        setColour (TooltipWindow::backgroundColourId, Colour (0xff2d3e4f));
        setColour (TooltipWindow::outlineColourId, Colours::transparentBlack);
        setColour (Slider::thumbColourId, ui::accent);
    }

    juce::Typeface::Ptr getTypefaceForFont (const juce::Font& f) override
    {
        if (f.getTypefaceName() == juce::Font::getDefaultSansSerifFontName())
            return ui::face (f.isBold() ? 2 : 0);
        return LookAndFeel_V4::getTypefaceForFont (f);
    }

    int getDefaultScrollbarWidth() override { return 10; }
    juce::Font getComboBoxFont (juce::ComboBox&) override { return ui::font (14.5f); }
    juce::Font getTextButtonFont (juce::TextButton&, int) override { return ui::font (14.5f, 1); }
    // Text behind a device name in lists, such as "(STOPPED)": only drawn, the names stay as they are.
    std::function<juce::String (const juce::String&)> suffixFor;
    juce::String shown (const juce::String& text) const { return suffixFor ? text + suffixFor (text) : text; }

    void drawPopupMenuItem (juce::Graphics& g, const juce::Rectangle<int>& area, bool separator, bool active, bool highlighted, bool ticked,
                            bool subMenu, const juce::String& text, const juce::String& shortcut, const juce::Drawable* icon, const juce::Colour* colour) override
    {
        LookAndFeel_V4::drawPopupMenuItem (g, area, separator, active, highlighted, ticked, subMenu, shown (text), shortcut, icon, colour);
    }
    void getIdealPopupMenuItemSize (const juce::String& text, bool separator, int standardHeight, int& width, int& height) override
    {
        LookAndFeel_V4::getIdealPopupMenuItemSize (shown (text), separator, standardHeight, width, height);
    }
    void drawLabel (juce::Graphics& g, juce::Label& label) override
    {
        if (dynamic_cast<juce::ComboBox*> (label.getParentComponent()) == nullptr || shown (label.getText()) == label.getText())
            return LookAndFeel_V4::drawLabel (g, label);
        g.setColour (label.findColour (juce::Label::textColourId));
        g.setFont (getLabelFont (label));
        g.drawFittedText (shown (label.getText()), getLabelBorderSize (label).subtractedFrom (label.getLocalBounds()), label.getJustificationType(), 1, 0.7f);
    }

    juce::Font getPopupMenuFont() override { return ui::font (15.0f); }

    void drawComboBox (juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& box) override
    {
        using namespace juce;
        const auto r = Rectangle<int> (w, h).toFloat().reduced (0.5f);
        g.setColour (box.isMouseOver (true) ? ui::field.brighter (0.12f) : ui::field);
        g.fillRoundedRectangle (r, 7.0f);
        if (box.hasKeyboardFocus (true))
        {
            g.setColour (ui::accent.withAlpha (0.8f));
            g.drawRoundedRectangle (r, 7.0f, 1.2f);
        }
        arrow (g, { (float) w - 15.0f, (float) h * 0.5f }, false, box.isEnabled() ? ui::secondary : ui::separator);
    }
    void positionComboBoxText (juce::ComboBox& box, juce::Label& l) override
    {
        l.setBounds (5, 1, box.getWidth() - 30, box.getHeight() - 2);
        l.setFont (getComboBoxFont (box));
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour& base, bool over, bool down) override
    {
        using namespace juce;
        const auto r = b.getLocalBounds().toFloat().reduced (0.5f);
        if (! b.getProperties().contains ("link"))
        {
            g.setColour (down ? base.brighter (0.05f) : over ? base.brighter (0.14f) : base);
            g.fillRoundedRectangle (r, 7.0f);
        }
        if (b.hasKeyboardFocus (true))
        {
            g.setColour (ui::accent.withAlpha (0.8f));
            g.drawRoundedRectangle (r, 7.0f, 1.2f);
        }
    }

    void drawButtonText (juce::Graphics& g, juce::TextButton& b, bool over, bool down) override
    {
        using namespace juce;
        if (! b.getProperties().contains ("link"))
            return LookAndFeel_V4::drawButtonText (g, b, over, down);
        const bool more = b.getProperties()["link"] == "more";
        auto r = b.getLocalBounds().toFloat();
        g.setFont (ui::font (14.5f, 1));
        if (more)
        {
            g.setColour (over ? ui::label : ui::label.withAlpha (0.92f));
            g.drawText (b.getButtonText(), r, Justification::centredLeft);
            arrow (g, { r.getRight() - 15.0f, r.getCentreY() }, b.getToggleState(), ui::secondary);
        }
        else
        {
            const auto colour = b.getProperties().contains ("linkColour") ? Colour ((uint32) (int) b.getProperties()["linkColour"]) : ui::accent;
            g.setColour (over ? colour.brighter (0.3f) : colour);
            g.drawText (b.getButtonText(), r, b.getProperties()["link"] == "right" ? Justification::centredRight : Justification::centredLeft);
        }
    }

    void drawToggleButton (juce::Graphics& g, juce::ToggleButton& b, bool highlighted, bool down) override
    {
        using namespace juce;
        if (! b.getProperties()["switch"])
        {
            LookAndFeel_V4::drawToggleButton (g, b, highlighted, down);
            return;
        }
        const bool on = b.getToggleState(), enabled = b.isEnabled();
        const auto track = b.getLocalBounds().toFloat().removeFromRight (36.0f).withSizeKeepingCentre (34.0f, 19.0f);
        g.setColour ((on ? ui::accent : Colour (0xff41546a)).withMultipliedAlpha (enabled ? 1.0f : 0.4f));
        g.fillRoundedRectangle (track, 9.5f);
        const float x = on ? track.getRight() - 9.5f : track.getX() + 9.5f;
        g.setColour (Colours::white.withAlpha (! enabled ? 0.3f : highlighted ? 1.0f : 0.93f));
        g.fillEllipse (Rectangle<float> (14.0f, 14.0f).withCentre ({ x, track.getCentreY() }));
        if (b.hasKeyboardFocus (true))
        {
            g.setColour (ui::label.withAlpha (0.7f));
            g.drawRoundedRectangle (track.expanded (2.0f), 11.0f, 1.2f);
        }
    }

    void drawPopupMenuBackground (juce::Graphics& g, int w, int h) override
    {
        g.fillAll (findColour (juce::PopupMenu::backgroundColourId));
        g.setColour (ui::separator);
        g.drawRect (0, 0, w, h);
    }

    void drawScrollbar (juce::Graphics& g, juce::ScrollBar& bar, int x, int y, int w, int h, bool vertical, int pos, int size, bool over, bool down) override
    {
        using namespace juce;
        g.setColour (bar.findColour (ScrollBar::thumbColourId).withAlpha (over || down ? 1.0f : 0.65f));
        const auto thumb = vertical ? Rectangle<int> (x, pos, w, size) : Rectangle<int> (pos, y, size, h);
        g.fillRoundedRectangle (thumb.toFloat().reduced (3.0f), 2.0f);
    }

    static void arrow (juce::Graphics& g, juce::Point<float> c, bool up, juce::Colour colour)
    {
        juce::Path p;
        const float d = up ? -2.2f : 2.2f;
        p.startNewSubPath (c.x - 4.4f, c.y - d);
        p.lineTo (c.x, c.y + d);
        p.lineTo (c.x + 4.4f, c.y - d);
        g.setColour (colour);
        g.strokePath (p, juce::PathStrokeType (1.7f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
};
