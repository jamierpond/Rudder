#include "PanelView.h"
#include "DragHandle.h"
#include "Icon.h"
#include "Keybinding.h"
#include "LineEdit.h"
#include "PanelFrame.h"
#include "TextFit.h"

#include <algorithm>
#include <array>
#include <utility>

namespace rudder
{
using namespace eacp;
using eacp::Graphics::Color;
using eacp::Graphics::Rect;

namespace
{
// The panel's palette: Grazer's palette colours, so the two read as one family.
const auto panelBackground = Color(0.094f, 0.094f, 0.11f, 1.f);
const auto divider = Color(1.f, 1.f, 1.f, 0.08f);
const auto text = Color(0.95f, 0.95f, 0.96f, 1.f);
const auto dimText = Color(1.f, 1.f, 1.f, 0.45f);
const auto selection = Color(0.35f, 0.51f, 1.f, 0.30f);
const auto accent = Color(0.35f, 0.51f, 1.f, 1.f);
const auto panelEdge = Color(1.f, 1.f, 1.f, 0.12f);
const auto grantedGreen = Color(0.39f, 0.83f, 0.49f, 1.f);
const auto errorRed = Color(0.88f, 0.39f, 0.36f, 1.f);
const auto pendingAmber = Color(0.95f, 0.75f, 0.35f, 1.f);
const auto faintText = Color(1.f, 1.f, 1.f, 0.3f);

const pond::PermissionsPanelColours permissionsPanelColours {
    text, panelBackground, selection, grantedGreen, errorRed, pendingAmber, accent, dimText, faintText};

constexpr auto previewButtonHeight = 28.f;
constexpr auto previewButtonInset = 14.f;
constexpr auto previewButtonGap = 8.f;

// The window's corner radius (panelWindowOptions in Main.cpp).
constexpr auto panelCornerRadius = 14.f;

// Tall enough above the query text for the grab handle's strip.
constexpr auto queryHeight = 54.f;
// Seven binding rows, the path and the error line fit above Done at the
// panel's default height.
constexpr auto settingsRowHeight = 36.f;
constexpr auto footerHeight = 28.f;
constexpr auto listShare = 0.58f;

const UI::Theme& theme()
{
    return UI::defaultTheme();
}

// A row's slot key: a small keycap at the right, where the favourite star
// goes, or just in front of the star on a favourite.
constexpr auto favouriteStarWidth = 26.f;
constexpr auto slotKeyWidth = 18.f;
constexpr auto slotKeyHeight = 18.f;
constexpr auto slotKeyGap = 6.f;
constexpr auto slotKeyCornerRadius = 4.f;
constexpr auto slotKeyFontSize = 11.f;
const auto slotKeyFill = Color(1.f, 1.f, 1.f, 0.10f);

Rect getSlotKeyBounds(const Rect& row, bool isFavourite)
{
    auto x = row.right() - favouriteStarWidth;

    if (isFavourite)
        x -= slotKeyGap + slotKeyWidth;

    return {x, row.y + (row.h - slotKeyHeight) / 2.f, slotKeyWidth, slotKeyHeight};
}

void paintSlotKey(UI::Graphics& g, const std::string& label, const Rect& keycap)
{
    g.setColour(slotKeyFill);
    g.fillRoundedRect(keycap, slotKeyCornerRadius);
    g.setColour(dimText);
    g.setFontSize(slotKeyFontSize);
    g.drawText(label, keycap, UI::Justification::Centred);
}

// The text cut to `width` with an ellipsis, in the font set on `g`.
std::string fitted(UI::Graphics& g, const std::string& text, float width)
{
    return ellipsized(text, width, [&](std::string_view part) { return g.measureText(part); });
}
} // namespace

// --- ResultsList ---------------------------------------------------------------

ResultsList::ResultsList()
{
    setInterceptsMouseClicks(true);
}

void ResultsList::setItems(const std::vector<RudderItem>& newItems,
                           int newSelected,
                           const std::vector<std::string>& newSlotKeys)
{
    items = newItems;
    slotKeys = newSlotKeys;
    selected = newSelected;
    scrollToSelection();
    repaint();
}

void ResultsList::setEditing(const std::optional<Line>& line, bool allSelected)
{
    if (!line)
        editScroll = 0.f;

    editing = line;
    editingAllSelected = line && allSelected;
    repaint();
}

void ResultsList::scrollToSelection()
{
    auto top = (float) selected * rowHeight;
    auto visible = std::max(getHeight() - 12.f, rowHeight);

    if (top < scroll)
        scroll = top;
    else if (top + rowHeight > scroll + visible)
        scroll = top + rowHeight - visible;

    auto maxScroll = std::max(0.f, (float) items.size() * rowHeight - visible);
    scroll = std::clamp(scroll, 0.f, maxScroll);
}

UI::ImageRef ResultsList::iconRef(const std::string& appId)
{
    if (auto found = textures.find(appId); found != textures.end())
        return found->second;

    auto* host = getHost();

    if (host == nullptr || !iconFor)
        return nullptr;

    auto& image = iconFor(appId);
    auto ref = image.isValid() ? host->getImageCache().get(image) : nullptr;
    textures[appId] = ref;
    return ref;
}

void ResultsList::paint(UI::Graphics& g)
{
    auto width = getWidth();

    if (items.empty())
    {
        g.setColour(dimText);
        g.drawText("No running app matches", {18.f, 10.f, width - 36.f, rowHeight});
        return;
    }

    for (auto index = 0; index < (int) items.size(); ++index)
    {
        auto y = 6.f + (float) index * rowHeight - scroll;

        if (y + rowHeight < 0.f || y > getHeight())
            continue;

        auto row = Rect {6.f, y, width - 12.f, rowHeight};
        auto& item = items[(std::size_t) index];

        if (index == selected)
        {
            g.setColour(selection);
            g.fillRoundedRect(row, 7.f);
        }

        // A closed app reads quieter: half-faded icon and title. Favourites
        // without an app of their own (a url, a path) and the web row have
        // icons by row id.
        auto byId = item.kind == "web" || (item.kind == "favourite" && item.appId.empty());
        auto iconKey = byId ? item.id : item.appId;

        if (auto icon = iconRef(iconKey))
            g.drawImage(icon, {row.x + 8.f, y + 6.f, 28.f, 28.f}, item.running ? 1.f : 0.55f);
        else if (item.kind == "web")
        {
            g.setColour(dimText);
            g.setFontSize(20.f);
            g.drawText("🌐", {row.x + 8.f, y, 28.f, rowHeight}, UI::Justification::Centred);
        }

        auto textArea = Rect {row.x + 46.f, y, row.w - 74.f, rowHeight};
        textArea.w -= paintSlotKeyOfRow(g, index, row);

        if (item.kind == "favourite")
        {
            g.setColour(Color(1.f, 0.84f, 0.43f, 1.f));
            g.setFontSize(14.f);
            g.drawText("★", {row.right() - 26.f, y, 20.f, rowHeight}, UI::Justification::Centred);
        }

        g.setColour(item.running ? text : Color(1.f, 1.f, 1.f, 0.7f));
        g.setFontSize(14.f);

        auto titleArea = item.subtitle.empty() ? textArea
                                               : textArea.withHeight(rowHeight * 0.62f);
        auto renaming = editing && index == selected;
        auto& title = renaming ? editing->text : item.title;

        // Renaming: the title is the editor, framed, with a caret.
        if (renaming)
        {
            auto box = Rect {titleArea.x - 4.f,
                             titleArea.y + titleArea.h / 2.f - 10.f,
                             titleArea.w + 8.f,
                             20.f};
            g.setColour(Color(0.f, 0.f, 0.f, 0.35f));
            g.fillRoundedRect(box, 4.f);
            g.setColour(accent);
            g.drawRoundedRect(box, 4.f, 1.f);

            // A title wider than the box scrolls, so the caret and what's
            // typed at it stay in view (it starts at the end of the title).
            auto cursor = std::clamp(editing->cursor, 0, (int) title.size());
            auto caret = g.measureText(title.substr(0, (std::size_t) cursor));
            auto width = g.measureText(title);
            auto visible = titleArea.w - 2.f;
            editScroll = line::scrollToCaret(caret, width, visible, editScroll);

            auto x = titleArea.x - editScroll;

            g.saveState();
            g.reduceClipRegion({titleArea.x, box.y, titleArea.w, box.h});
            if (editingAllSelected)
            {
                g.setColour(accent.withAlpha(0.45f));
                g.fillRect({x, box.y + 3.f, width, box.h - 6.f});
            }
            else
                g.fillRect({x + caret, box.y + 3.f, 1.5f, box.h - 6.f});

            g.setColour(text);
            g.drawText(title, {x, titleArea.y, width + 4.f, titleArea.h});
            g.restoreState();
        }

        if (item.subtitle.empty())
        {
            if (!renaming)
                g.drawText(fitted(g, title, textArea.w), textArea);
        }
        else
        {
            if (!renaming)
                g.drawText(fitted(g, title, titleArea.w), titleArea);

            g.setColour(dimText);
            g.setFontSize(11.f);
            g.drawText(fitted(g, item.subtitle, textArea.w),
                       {textArea.x, y + rowHeight * 0.5f, textArea.w, rowHeight * 0.45f});
        }
    }
}

float ResultsList::paintSlotKeyOfRow(UI::Graphics& g,
                                     int index,
                                     const Rect& row) const
{
    auto position = (std::size_t) index;

    if (position >= slotKeys.size() || slotKeys[position].empty())
        return 0.f;

    auto isFavourite = items[position].kind == "favourite";
    paintSlotKey(g, slotKeys[position], getSlotKeyBounds(row, isFavourite));

    // On a favourite the keycap sits in front of the star, over the text's end.
    if (isFavourite)
        return slotKeyWidth + slotKeyGap;

    return 0.f;
}

void ResultsList::mouseDown(const UI::MouseEvent& event)
{
    auto index = (int) ((event.position.y - 6.f + scroll) / rowHeight);

    if (index >= 0 && index < (int) items.size())
        onChoose(index);
}

bool ResultsList::mouseWheelMove(const UI::MouseEvent& event)
{
    auto visible = std::max(getHeight() - 12.f, rowHeight);
    auto maxScroll = std::max(0.f, (float) items.size() * rowHeight - visible);
    auto step = event.preciseWheel ? event.wheelDelta.y : event.wheelDelta.y * rowHeight;

    scroll = std::clamp(scroll - step, 0.f, maxScroll);
    repaint();
    return true;
}

// --- PreviewPane ---------------------------------------------------------------

PreviewPane::PreviewPane()
{
    addAndMakeVisible(grant);
    addAndMakeVisible(screenRecording);
    grant.setVisible(false);
    screenRecording.setVisible(false);
}

void PreviewPane::setPreview(const RudderItem* item,
                             std::vector<std::string> windowsToShow,
                             bool snapshotShown,
                             bool trusted)
{
    title = item != nullptr ? item->title : std::string {};
    appId = item != nullptr ? item->appId : std::string {};
    windows = std::move(windowsToShow);
    shown = snapshotShown;
    grant.setVisible(!trusted);
    resized();
    repaint();
}

void PreviewPane::setScreenRecordingState(ScreenRecordingState state)
{
    screenRecording.setVisible(state != ScreenRecordingState::allowed);

    if (state == ScreenRecordingState::waitingForRelaunch)
        screenRecording.setText("Relaunch Rudder for window previews…");
    else
        screenRecording.setText("Allow Screen Recording for window previews…");

    resized();
}

void PreviewPane::resized()
{
    auto buttons = getLocalBounds().inset(previewButtonInset, 0.f);
    buttons.removeFromBottom(previewButtonInset);

    for (auto* button: {&grant, &screenRecording})
    {
        if (!button->isVisible())
            continue;

        button->setBounds(buttons.removeFromBottom(previewButtonHeight));
        buttons.removeFromBottom(previewButtonGap);
    }
}

void PreviewPane::paint(UI::Graphics& g)
{
    g.setColour(divider);
    g.fillRect({0.f, 0.f, 1.f, getHeight()});

    if (title.empty())
        return;

    auto width = getWidth();

    if (icons != nullptr)
        if (auto icon = icons->iconRef(appId))
            g.drawImage(icon, {(width - 64.f) / 2.f, 20.f, 64.f, 64.f});

    g.setColour(text);
    g.setFontSize(15.f);
    g.setFontStyle(Text::FontStyle::Bold);
    g.drawText(title, {12.f, 92.f, width - 24.f, 24.f}, UI::Justification::Centred);

    g.setFontStyle(Text::FontStyle::Regular);
    g.setFontSize(12.f);

    auto y = 128.f;
    auto shown = std::min<std::size_t>(windows.size(), 7);

    for (std::size_t i = 0; i < shown; ++i, y += 21.f)
    {
        auto front = i == 0 && shown;
        auto line = Rect {16.f, y, width - 32.f, 20.f};

        if (front)
        {
            g.setColour(accent);
            g.fillRoundedRect({line.x, y + 7.f, 6.f, 6.f}, 3.f);
        }

        g.setColour(front ? text : dimText);
        g.drawText(windows[i], line.inset(12.f, 0.f).withX(line.x + 12.f));
    }
}

// --- Query field ---------------------------------------------------------------

namespace
{
// eacp's TextEditor draws its text this far in from its left edge
// (editorTextInset in Widgets.cpp); the block caret has to land on the same
// glyphs.
constexpr auto editorTextInset = 6.f;
constexpr auto blockCaretAlpha = 0.55f;
constexpr auto blockCaretVerticalInset = 3.f;
constexpr auto modeLabelFontSize = 10.f;
constexpr auto modeLabelRightInset = 4.f;
const auto transparent = Color(0.f, 0.f, 0.f, 0.f);

// The character the block covers: the one after the caret, or a space at
// the end of the text so the block still has a width.
std::string getCharacterUnderCaret(const std::string& text, int caret)
{
    auto next = line::right(Line {text, caret}).cursor;

    if (next == caret)
        return " ";

    return text.substr((std::size_t) caret, (std::size_t) (next - caret));
}
} // namespace

void SwitcherPage::setNormalMode(bool isNormal)
{
    normalMode = isNormal;
    // eacp's thin caret is drawn in the accent colour: hidden under the block.
    query.setAccentColour(isNormal ? transparent : accent);
    // Always: the block follows the caret, and the field's own repaint skips this page.
    repaint();
}

void SwitcherPage::paintOverChildren(UI::Graphics& g)
{
    if (!normalMode)
        return;

    paintBlockCaret(g);
    paintModeLabel(g);
}

void SwitcherPage::paintBlockCaret(UI::Graphics& g)
{
    auto scope = UI::Graphics::ScopedState {g};
    auto field = query.getBounds();
    g.setFont(queryFont);

    auto content = query.getText();
    auto caret = std::clamp(query.getCaretPosition(), 0, (int) content.size());
    auto caretX = g.measureText(std::string_view(content).substr(0, (std::size_t) caret));
    auto visible = field.w - editorTextInset * 2.f;
    blockScroll = line::scrollToCaret(caretX, g.measureText(content), visible, blockScroll);

    auto blockWidth = g.measureText(getCharacterUnderCaret(content, caret));
    auto left = field.x + editorTextInset - blockScroll + caretX;

    g.setColour(text.withAlpha(blockCaretAlpha));
    g.fillRect({left,
                field.y + blockCaretVerticalInset,
                blockWidth,
                field.h - blockCaretVerticalInset * 2.f});
}

void SwitcherPage::paintModeLabel(UI::Graphics& g)
{
    auto scope = UI::Graphics::ScopedState {g};
    auto field = query.getBounds();
    auto labelFont = queryFont;
    labelFont.pointSize = modeLabelFontSize;
    g.setFont(labelFont);

    constexpr auto label = std::string_view("NORMAL");
    auto labelWidth = g.measureText(label);
    auto baseline = field.y + (field.h - g.lineHeight()) * 0.5f + g.ascent();

    g.setColour(dimText);
    g.drawText(label, {field.x + field.w - labelWidth - modeLabelRightInset, baseline});
}

// --- Pages ---------------------------------------------------------------------

SwitcherPage::SwitcherPage()
{
    auto font = Text::Font {};
    font.family = "Helvetica Neue";
    font.pointSize = 18.f;

    queryFont = font;
    query.setFont(font);
    query.setDrawsFrame(false);
    query.setPlaceholder("Switch to…");
    query.setColour(text);
    query.setWantsKeyboardFocus(true);

    footer.setColour(dimText);
    footer.setFontSize(11.f);
    footer.setJustification(UI::Justification::Right);

    preview.icons = &list;

    addChildren({query, list, preview, footer});
}

void SwitcherPage::resized()
{
    auto area = getLocalBounds();

    // Clear of the grab handle's strip along the top.
    auto header = area.removeFromTop(queryHeight);
    query.setBounds({header.x + 18.f,
                     header.y + moveStripHeight,
                     header.w - 36.f,
                     header.h - moveStripHeight - 10.f});
    footer.setBounds(area.removeFromBottom(footerHeight).inset(14.f, 0.f));

    list.setBounds(area.removeFromLeft(area.w * listShare));
    preview.setBounds(area);
}

void SwitcherPage::paint(UI::Graphics& g)
{
    g.setColour(divider);
    g.fillRect({0.f, queryHeight - 1.f, getWidth(), 1.f});
    g.fillRect({0.f, getHeight() - footerHeight, getWidth(), 1.f});
}

SettingsPage::SettingsPage()
{
    title.setFontSize(15.f);
    title.setFontStyle(Text::FontStyle::Bold);
    error.setColour(errorRed);
    error.setFontSize(12.f);

    for (auto* caption: {&summonCaption,
                         &backCaption,
                         &cycleCaption,
                         &quitCaption,
                         &favouriteCaption,
                         &renameCaption,
                         &accessibilityCaption})
        caption->setColour(text);

    favouritesPath.setColour(dimText);
    favouritesPath.setFontSize(11.f);

    addChildren({title,
                 summonCaption,
                 summonChord,
                 backCaption,
                 backChord,
                 cycleCaption,
                 cycleChord,
                 quitCaption,
                 quitChord,
                 favouriteCaption,
                 favouriteChord,
                 renameCaption,
                 renameChord,
                 favouritesPath,
                 error,
                 accessibilityCaption,
                 accessibility,
                 done});
}

void SettingsPage::resized()
{
    auto area = getLocalBounds().inset(18.f, 0.f);

    title.setBounds(area.removeFromTop(queryHeight));
    area.removeFromTop(8.f);

    auto row = [&](UI::Label& caption, UI::Button& control)
    {
        auto line = area.removeFromTop(settingsRowHeight);
        control.setBounds(line.removeFromRight(160.f).inset(0.f, 6.f));
        caption.setBounds(line);
    };

    row(summonCaption, summonChord);
    row(backCaption, backChord);
    row(cycleCaption, cycleChord);
    row(quitCaption, quitChord);
    row(favouriteCaption, favouriteChord);
    row(renameCaption, renameChord);
    row(accessibilityCaption, accessibility);
    favouritesPath.setBounds(area.removeFromTop(22.f));
    error.setBounds(area.removeFromTop(22.f));

    done.setBounds(area.removeFromBottom(46.f).removeFromRight(90.f).inset(0.f, 9.f));
}

void SettingsPage::paint(UI::Graphics& g)
{
    g.setColour(divider);
    g.fillRect({0.f, queryHeight - 1.f, getWidth(), 1.f});
}

DragTile::DragTile()
{
    setInterceptsMouseClicks(true);
}

void DragTile::paint(UI::Graphics& g)
{
    auto bounds = getLocalBounds();

    g.setColour(Color(1.f, 1.f, 1.f, 0.04f));
    g.fillRoundedRect(bounds, 14.f);
    g.setColour(grantedGreen.withAlpha(0.8f));
    g.drawRoundedRect(bounds.inset(0.5f), 14.f, 1.f);

    if (icon == nullptr)
        if (auto* host = getHost())
            icon = host->getImageCache().get(loadAppIcon());

    if (icon != nullptr)
        g.drawImage(icon, {(bounds.w - 64.f) / 2.f, 14.f, 64.f, 64.f});

    g.setColour(text);
    g.setFontSize(12.f);
    g.drawText("Drag Rudder into the list",
               {0.f, 84.f, bounds.w, 20.f},
               UI::Justification::Centred);
}

void DragTile::mouseDown(const UI::MouseEvent&)
{
    onDragStart();
}

AccessibilityOverlay::AccessibilityOverlay()
{
    setInterceptsMouseClicks(true);
    addChildren({tile, openSettings, resetPermissions});
}

Rect AccessibilityOverlay::card() const
{
    auto bounds = getLocalBounds();
    return {(bounds.w - 500.f) / 2.f, (bounds.h - 384.f) / 2.f, 500.f, 384.f};
}

void AccessibilityOverlay::resized()
{
    auto area = card();
    tile.setBounds({area.x + (area.w - 220.f) / 2.f, area.y + 92.f, 220.f, 112.f});
    auto buttons = resetPermissions.isVisible() ? 2.f : 1.f;
    auto left = area.x + (area.w - (220.f * buttons + 12.f * (buttons - 1.f))) / 2.f;
    openSettings.setBounds({left, area.bottom() - 52.f, 220.f, 28.f});
    resetPermissions.setBounds({left + 232.f, area.bottom() - 52.f, 220.f, 28.f});
}

void AccessibilityOverlay::paint(UI::Graphics& g)
{
    g.fillAll(Color(0.f, 0.f, 0.f, 0.5f));

    auto area = card();
    g.setColour(Color(0.15f, 0.15f, 0.18f, 1.f));
    g.fillRoundedRect(area, 22.f);

    auto line = [&](const char* words, float y, float size, Color colour)
    {
        g.setFontSize(size);
        g.setColour(colour);
        g.drawText(words, {area.x, area.y + y, area.w, size + 6.f}, UI::Justification::Centred);
    };

    g.setFontStyle(Text::FontStyle::Bold);
    line("Unlock Rudder", 22.f, 19.f, text);
    g.setFontStyle(Text::FontStyle::Regular);
    line("Rudder is running, but it needs macOS Accessibility", 54.f, 12.f, dimText);
    line("access to preview and switch to other apps' windows.", 70.f, 12.f, dimText);

    auto steps = area.y + 216.f;
    auto step = [&](const char* words, float y)
    {
        g.setFontSize(11.f);
        g.setColour(dimText);
        g.drawText(words, {area.x + 36.f, steps + y, area.w - 60.f, 16.f});
    };

    step("1. Start dragging the icon: System Settings opens at", 0.f);
    step("    Privacy & Security › Accessibility.", 15.f);
    step("2. Drop it into the list, or press + there and choose Rudder.", 32.f);
    step("3. Turn Rudder on. This goes away by itself.", 49.f);

    if (resetPermissions.isVisible())
        step("Already on but still locked? Reset permissions, then turn it on again.", 72.f);
}

EdgeGrip::EdgeGrip()
{
    setInterceptsMouseClicks(true);
}

bool EdgeGrip::hitTest(Graphics::Point localPoint) const
{
    return frameEdgesAt(localPoint.x, localPoint.y, getWidth(), getHeight()) != 0;
}

void EdgeGrip::mouseMove(const UI::MouseEvent& event)
{
    auto under = frameEdgesAt(event.position.x, event.position.y, getWidth(), getHeight());

    // eacp has no diagonal cursors: a corner shows the up-down one.
    if ((under & (frameEdge::top | frameEdge::bottom)) != 0)
        setMouseCursor(Graphics::MouseCursor::ResizeUpDown);
    else if (under != 0)
        setMouseCursor(Graphics::MouseCursor::ResizeLeftRight);
    else
        setMouseCursor(Graphics::MouseCursor::Default);
}

void EdgeGrip::mouseDown(const UI::MouseEvent& event)
{
    edges = frameEdgesAt(event.position.x, event.position.y, getWidth(), getHeight());
    onFrameDrag(FrameDrag::begin, edges, event.position);
}

void EdgeGrip::mouseDrag(const UI::MouseEvent& event)
{
    onFrameDrag(FrameDrag::update, edges, event.position);
}

void EdgeGrip::mouseUp(const UI::MouseEvent& event)
{
    onFrameDrag(FrameDrag::end, edges, event.position);
}

GrabHandle::GrabHandle()
{
    setInterceptsMouseClicks(true);
}

bool GrabHandle::hitTest(Graphics::Point localPoint) const
{
    return pressMovesPanel(localPoint.x, localPoint.y, getWidth(), getHeight());
}

void GrabHandle::setLit(bool shouldLight)
{
    if (hovered == shouldLight)
        return;

    hovered = shouldLight;
    repaint();
}

void GrabHandle::paint(UI::Graphics& g)
{
    auto bar = dragHandleBar(getWidth());
    auto lit = hovered || pressed;

    g.setColour(Color(1.f, 1.f, 1.f, lit ? 0.5f : 0.18f));
    g.fillRoundedRect({bar.x, bar.y, bar.width, bar.height}, bar.height / 2.f);
}

// eacp has no open- or closed-hand cursor: the arrow it is.
void GrabHandle::mouseMove(const UI::MouseEvent& event)
{
    setMouseCursor(Graphics::MouseCursor::Default);
    setLit(overDragHandle(event.position.x, event.position.y, getWidth()));
}

void GrabHandle::mouseExit(const UI::MouseEvent&)
{
    setLit(false);
}

void GrabHandle::mouseDown(const UI::MouseEvent& event)
{
    pressed = true;
    repaint();
    onFrameDrag(FrameDrag::begin, 0, event.position);
}

void GrabHandle::mouseDrag(const UI::MouseEvent& event)
{
    onFrameDrag(FrameDrag::update, 0, event.position);
}

void GrabHandle::mouseUp(const UI::MouseEvent& event)
{
    pressed = false;
    repaint();
    onFrameDrag(FrameDrag::end, 0, event.position);
}

void GrabHandle::mouseDoubleClick(const UI::MouseEvent& event)
{
    onFrameDrag(FrameDrag::reset, 0, event.position);
}

PanelRoot::PanelRoot()
    : permissions(rudder::permissions::makePermissionsPanelSettings(permissionsPanelColours))
{
    // eacp components start visible, so the two that wait are hidden here.
    // The grip and the handle last: topmost, so the edge band and the top
    // strip are theirs everywhere, the handle over the grip.
    addChildren({switcher, settings, overlay, permissions, grip, handle});
    settings.setVisible(false);
    overlay.setVisible(false);
    permissions.setVisible(false);

    grip.onFrameDrag = [this](auto phase, auto edges, auto at)
    { onFrameDrag(phase, edges, at); };
    handle.onFrameDrag = [this](auto phase, auto edges, auto at)
    { onFrameDrag(phase, edges, at); };
}

void PanelRoot::resized()
{
    switcher.setBounds(getLocalBounds());
    settings.setBounds(getLocalBounds());
    overlay.setBounds(getLocalBounds());
    permissions.setBounds(getLocalBounds());
    grip.setBounds(getLocalBounds());
    handle.setBounds(getLocalBounds());
}

void PanelRoot::paint(UI::Graphics& g)
{
    g.fillAll(panelBackground);
}

// A hairline just inside the window's rounded edge, so the panel stands off a
// dark window behind it. Inset half a point so the whole stroke is inside the
// clip, its radius by as much so it runs parallel to the window's corners.
void PanelRoot::paintOverChildren(UI::Graphics& g)
{
    g.setColour(panelEdge);
    g.drawRoundedRect(getLocalBounds().inset(0.5f), panelCornerRadius - 0.5f, 1.f);
}

// --- PanelView -----------------------------------------------------------------

PanelView::PanelView()
{
    setFontFamily("Helvetica Neue");
    setFontPointSize(13.f);
    setBackgroundColour(panelBackground);
    setTabMovesFocus(false);
    setRootComponent(root);

    auto& switcher = root.switcher;
    switcher.query.onTextChange = [this](const std::string& text) { onQueryChange(text); };
    switcher.list.onChoose = [this](int index) { onChoose(index); };
    switcher.list.iconFor = [this](const std::string& id) -> const Graphics::Image&
    { return iconFor(id); };
    switcher.preview.grant.onClick = [this] { onRequestAccessibility(); };
    switcher.preview.screenRecording.onClick = [this] { showPermissions(false); };

    auto& settings = root.settings;
    settings.summonChord.onClick = [this] { startCapture("summon"); };
    settings.backChord.onClick = [this] { startCapture("back"); };
    settings.cycleChord.onClick = [this] { startCapture("cycle"); };
    settings.quitChord.onClick = [this] { startCapture("quit"); };
    settings.favouriteChord.onClick = [this] { startCapture("favourite"); };
    settings.renameChord.onClick = [this] { startCapture("rename"); };
    settings.accessibility.onClick = [this] { onRequestAccessibility(); };
    settings.done.onClick = [this] { onCloseSettings(); };

    root.overlay.tile.onDragStart = [this] { onUnlockDrag(); };
    root.overlay.openSettings.onClick = [this] { onRequestAccessibility(); };
    root.overlay.resetPermissions.onClick = [this] { onResetPermissions(); };

    root.permissions.onClosed = [this]
    {
        root.permissions.setVisible(false);
        focusPageUnderPermissions();
    };
    root.permissions.onRelaunch = [this] { onRelaunch(); };

    root.onFrameDrag = [this](auto phase, auto edges, auto at)
    { onFrameDrag(phase, edges, at); };
}

void PanelView::setPermissionsResettable(bool can)
{
    root.overlay.resetPermissions.setVisible(can);
    root.overlay.resized();
}

void PanelView::showPermissions(bool confirmReset)
{
    root.permissions.setVisible(true);
    root.switcher.query.giveAwayKeyboardFocus();
    root.permissions.show(confirmReset);
}

void PanelView::closePermissions()
{
    if (permissionsShown())
        root.permissions.close();
}

void PanelView::focusPageUnderPermissions()
{
    if (!settingsOpen() && !accessibilityGateShown())
        root.switcher.query.grabKeyboardFocus();
}

void PanelView::setScreenRecordingState(ScreenRecordingState state)
{
    root.switcher.preview.setScreenRecordingState(state);
}

void PanelView::setAccessibilityGate(bool show)
{
    if (root.overlay.isVisible() != show)
        root.overlay.setVisible(show);

    // Typing into the switcher behind the cover would preview nothing.
    if (show)
        root.switcher.query.giveAwayKeyboardFocus();
    else if (!settingsOpen())
        root.switcher.query.grabKeyboardFocus();
}

void PanelView::reset(bool showSettings)
{
    capturing.clear();
    stopRenaming();
    root.switcher.query.setText({});
    searchBox = {};
    showSearchBox();
    showPage(showSettings);
}

void PanelView::showPage(bool showSettings)
{
    root.switcher.setVisible(!showSettings);
    root.settings.setVisible(showSettings);

    if (showSettings)
        root.switcher.query.giveAwayKeyboardFocus();
    else
        root.switcher.query.grabKeyboardFocus();
}

void PanelView::setModel(const PanelModel& model)
{
    auto& switcher = root.switcher;
    switcher.list.setItems(model.items, model.selected, model.slotKeys);

    auto* item = model.selected < (int) model.items.size()
                     ? &model.items[(std::size_t) model.selected]
                     : nullptr;

    switcher.preview.setPreview(
        item, model.previewWindows, model.previewShown, trusted);
}

void PanelView::setSettings(const SettingsModel& model)
{
    settingsModel = model;
    trusted = model.accessibilityTrusted;

    auto& settings = root.settings;
    settings.summonChord.setText(getChordButtonText("summon", model.summonLabel));
    settings.backChord.setText(getChordButtonText("back", model.backLabel));
    settings.cycleChord.setText(getChordButtonText("cycle", model.cycleLabel));
    settings.quitChord.setText(getChordButtonText("quit", model.quitLabel));
    settings.favouriteChord.setText(
        getChordButtonText("favourite", model.favouriteLabel));
    settings.renameChord.setText(getChordButtonText("rename", model.renameLabel));
    settings.favouritesPath.setText("Favourites file: " + model.favouritesPath);
    settings.error.setText(model.error);
    settings.accessibility.setText(model.accessibilityTrusted ? "Allowed" : "Allow…");

    updateFooter();
    root.switcher.preview.grant.setVisible(!trusted);

    if (!settingsOpen())
        root.switcher.query.grabKeyboardFocus();
}

std::string PanelView::getChordButtonText(const std::string& action,
                                          const std::string& label) const
{
    if (capturing == action)
        return "Press keys…";

    return label;
}

void PanelView::setFooterError(const std::string& error)
{
    footerError = error;
    updateFooter();
}

void PanelView::setFooterHint(const std::string& hint)
{
    footerHint = hint;
    updateFooter();
}

void PanelView::updateFooter()
{
    auto& footer = root.switcher.footer;
    auto& model = settingsModel;

    if (!footerError.empty())
    {
        footer.setColour(errorRed);
        footer.setText(footerError);
        return;
    }

    footer.setColour(dimText);

    if (!footerHint.empty())
    {
        footer.setText(footerHint);
        return;
    }

    footer.setText(model.summonLabel + " switch   ·   " + model.backLabel + " back   ·   "
                   + model.favouriteLabel + " favourite   ·   " + model.renameLabel
                   + " rename   ·   " + model.quitLabel + " quit app or close tab");
}

void PanelView::startCapture(const std::string& action)
{
    capturing = action;
    onCaptureStart();
    setSettings(settingsModel);
}

void PanelView::recordChord(const Graphics::KeyEvent& event)
{
    auto action = capturing;

    if (event.keyCode == Graphics::KeyCode::Escape)
    {
        capturing.clear();
        onCaptureEnd(action, {});
        setSettings(settingsModel);
        return;
    }

    auto key = keyNameFor(event.keyCode);

    // A lone modifier press reports no usable key; keep listening.
    if (!key)
        return;

    auto chord = Chord {};
    chord.control = event.modifiers.control;
    chord.option = event.modifiers.alt;
    chord.shift = event.modifiers.shift;
    chord.command = event.modifiers.command;
    chord.key = *key;

    capturing.clear();
    onCaptureEnd(action, serialiseChord(chord));
}

void PanelView::render(GPU::Frame& frame)
{
    ComponentHost::render(frame);
    onFrame();
}

namespace
{
// fzf's emacs keys, for the query field and the rename editor alike.
std::optional<Line> emacsEdit(const Line& current, const Graphics::KeyEvent& event)
{
    using namespace Graphics;

    auto& mods = event.modifiers;

    if (mods.shift)
        return std::nullopt;

    auto edited = std::optional<Line> {};

    // The Cocoa text field's line keys, which browsers honour: cmd+backspace
    // clears to the start, cmd+delete to the end, cmd+arrows jump there.
    if (mods.command)
    {
        if (mods.control || mods.alt)
            return std::nullopt;

        switch (event.keyCode)
        {
            case KeyCode::Delete: edited = line::deleteToStart(current); break;
            case KeyCode::ForwardDelete: edited = line::deleteToEnd(current); break;
            case KeyCode::LeftArrow: edited = line::start(current); break;
            case KeyCode::RightArrow: edited = line::end(current); break;
            default: break;
        }
    }
    else if (mods.control && !mods.alt)
    {
        switch (event.keyCode)
        {
            case KeyCode::W: edited = line::deleteWhitespaceWord(current); break;
            case KeyCode::U: edited = line::deleteToStart(current); break;
            case KeyCode::K: edited = line::deleteToEnd(current); break;
            case KeyCode::A: edited = line::start(current); break;
            case KeyCode::E: edited = line::end(current); break;
            case KeyCode::B: edited = line::left(current); break;
            case KeyCode::F: edited = line::right(current); break;
            case KeyCode::H: edited = line::backspace(current); break;
            case KeyCode::D: edited = line::deleteForward(current); break;
            default: break;
        }
    }
    else if (mods.alt && !mods.control)
    {
        switch (event.keyCode)
        {
            case KeyCode::B: edited = line::wordLeft(current); break;
            case KeyCode::F: edited = line::wordRight(current); break;
            case KeyCode::Delete: edited = line::deleteWord(current); break;
            case KeyCode::LeftArrow: edited = line::wordLeft(current); break;
            case KeyCode::RightArrow: edited = line::wordRight(current); break;
            default: break;
        }
    }

    return edited;
}

// What a key press types, if anything: no control characters, and none of
// the private-use code points macOS gives arrows and function keys.
std::optional<std::string> typedText(const Graphics::KeyEvent& event)
{
    auto& mods = event.modifiers;

    if (mods.command || mods.control || event.characters.empty())
        return std::nullopt;

    for (auto c: event.characters)
        if ((unsigned char) c < 0x20 || c == 0x7f)
            return std::nullopt;

    auto& text = event.characters;

    if (text.size() >= 3 && (unsigned char) text[0] == 0xEF
        && (unsigned char) text[1] >= 0x9C && (unsigned char) text[1] <= 0xA3)
        return std::nullopt;

    return text;
}
} // namespace

bool PanelView::editQuery(const Graphics::KeyEvent& event)
{
    auto& query = root.switcher.query;
    auto current = Line {query.getText(), query.getCaretPosition()};
    auto edited = emacsEdit(current, event);

    if (!edited)
        return false;

    // An edit re-filters and re-previews exactly as typing does.
    if (edited->text != current.text)
        query.setText(edited->text, true);

    query.setCaretPosition(edited->cursor);
    return true;
}

namespace
{
// Far enough past either end of any list that moveSelection clamps to it.
constexpr auto pastEveryRow = 1'000'000;

struct KeyCodeSpecialKey
{
    uint16_t keyCode;
    searchkeys::SpecialKey special;
};

constexpr auto specialKeysByCode = std::array {
    KeyCodeSpecialKey {Graphics::KeyCode::Escape, searchkeys::SpecialKey::escape},
    KeyCodeSpecialKey {Graphics::KeyCode::Return, searchkeys::SpecialKey::enter},
    KeyCodeSpecialKey {Graphics::KeyCode::UpArrow, searchkeys::SpecialKey::upArrow},
    KeyCodeSpecialKey {Graphics::KeyCode::DownArrow, searchkeys::SpecialKey::downArrow},
    KeyCodeSpecialKey {Graphics::KeyCode::LeftArrow, searchkeys::SpecialKey::leftArrow},
    KeyCodeSpecialKey {Graphics::KeyCode::RightArrow, searchkeys::SpecialKey::rightArrow},
    KeyCodeSpecialKey {Graphics::KeyCode::Delete, searchkeys::SpecialKey::backspace},
    KeyCodeSpecialKey {Graphics::KeyCode::ForwardDelete, searchkeys::SpecialKey::forwardDelete},
    KeyCodeSpecialKey {Graphics::KeyCode::Home, searchkeys::SpecialKey::home},
    KeyCodeSpecialKey {Graphics::KeyCode::End, searchkeys::SpecialKey::end},
};

searchkeys::SpecialKey getSpecialKey(const Graphics::KeyEvent& event)
{
    auto found = std::ranges::find(specialKeysByCode, event.keyCode, &KeyCodeSpecialKey::keyCode);
    return found == specialKeysByCode.end() ? searchkeys::SpecialKey::none : found->special;
}

searchkeys::Key makeSearchKey(const Graphics::KeyEvent& event)
{
    auto key = searchkeys::Key {};
    key.special = getSpecialKey(event);
    key.characters = typedText(event).value_or("");
    key.command = event.modifiers.command;
    key.control = event.modifiers.control;
    key.alt = event.modifiers.alt;
    return key;
}
} // namespace

bool PanelView::handleSearchKey(const Graphics::KeyEvent& event)
{
    // The field may have changed under the box: emacs chords, completion, a click.
    searchBox.setTextAndCaret(root.switcher.query.getText(), root.switcher.query.getCaretPosition());

    auto action = searchBox.handleKey(makeSearchKey(event));

    if (action == searchkeys::Action::passThrough)
        return false;

    showSearchBox();
    performSearchAction(action);
    return true;
}

void PanelView::showSearchBox()
{
    auto& query = root.switcher.query;

    // A text change re-filters and re-previews exactly as typing does.
    if (searchBox.getText() != query.getText())
        query.setText(searchBox.getText(), true);

    query.setCaretPosition(searchBox.getCaret());

    if (searchBox.isNormalMode() != root.switcher.isNormalMode())
        onSearchModeChange(searchBox.isNormalMode());

    root.switcher.setNormalMode(searchBox.isNormalMode());
}

void PanelView::performSearchAction(searchkeys::Action action)
{
    using searchkeys::Action;
    using Effect = void (*)(PanelView&);

    struct ActionEffect
    {
        Action action;
        Effect effect;
    };

    static constexpr auto effects = std::array {
        ActionEffect {Action::moveHighlightDown, [](PanelView& p) { p.onMove(1); }},
        ActionEffect {Action::moveHighlightUp, [](PanelView& p) { p.onMove(-1); }},
        ActionEffect {Action::moveHighlightToFirst, [](PanelView& p) { p.onMove(-pastEveryRow); }},
        ActionEffect {Action::moveHighlightToLast, [](PanelView& p) { p.onMove(pastEveryRow); }},
        ActionEffect {Action::openHighlighted, [](PanelView& p) { p.onAccept(); }},
        // Rudder has no tabs to open into: ⌘Enter opens like Enter.
        ActionEffect {Action::openHighlightedInNewTab, [](PanelView& p) { p.onAccept(); }},
        ActionEffect {Action::starHighlighted, [](PanelView& p) { p.onToggleFavourite(); }},
        ActionEffect {Action::closeSearch, [](PanelView& p) { p.onCancel(); }},
    };

    for (auto& entry: effects)
        if (entry.action == action)
            entry.effect(*this);
}

void PanelView::stopRenaming()
{
    renaming.reset();
    renameAllSelected = false;
    root.switcher.list.setEditing(std::nullopt);
}

void PanelView::editRename(const Graphics::KeyEvent& event)
{
    using namespace Graphics;

    auto key = event.keyCode;
    auto plain = !event.modifiers.command && !event.modifiers.control
                 && !event.modifiers.alt;

    if (key == KeyCode::Escape)
    {
        stopRenaming();
        return;
    }

    if (key == KeyCode::Return)
    {
        auto name = renaming->text;
        stopRenaming();
        onRename(name);
        return;
    }

    auto edited = emacsEdit(*renaming, event);

    if (!edited && plain)
    {
        if (key == KeyCode::Delete)
            edited = line::backspace(*renaming);
        else if (key == KeyCode::ForwardDelete)
            edited = line::deleteForward(*renaming);
        else if (key == KeyCode::LeftArrow)
            edited = line::left(*renaming);
        else if (key == KeyCode::RightArrow)
            edited = line::right(*renaming);
    }

    auto typed = std::optional<std::string> {};

    if (!edited && !event.modifiers.command && !event.modifiers.control)
        if ((typed = typedText(event)))
            edited = line::insert(*renaming, *typed);

    if (!edited)
        return;

    // The whole title is selected: what's typed replaces it, a deletion
    // clears it, a cursor move just drops the selection.
    if (renameAllSelected)
    {
        if (typed)
            edited = Line {*typed, (int) typed->size()};
        else if (edited->text.size() < renaming->text.size())
            edited = Line {};

        renameAllSelected = false;
    }

    renaming = *edited;
    root.switcher.list.setEditing(renaming, renameAllSelected);
}

void PanelView::keyDown(const Graphics::KeyEvent& event)
{
    using namespace Graphics;

    lastKeyTime = event.timestamp;

    if (!capturing.empty())
    {
        recordChord(event);
        return;
    }

    auto key = event.keyCode;

    if (permissionsShown())
    {
        root.permissions.keyDown(event);
        return;
    }

    if (accessibilityGateShown())
    {
        if (key == KeyCode::Escape)
            onCancel();

        return;
    }

    if (settingsOpen())
    {
        if (key == KeyCode::Escape)
            onCancel();
        else
            ComponentHost::keyDown(event);

        return;
    }

    handleListKey(event);
}

void PanelView::handleListKey(const Graphics::KeyEvent& event)
{
    if (renaming)
        editRename(event);
    else if (!handleCycleKey(event) && !handleSearchKey(event))
        handleSwitcherKey(event);
}

bool PanelView::handleCycleKey(const Graphics::KeyEvent& event)
{
    auto cycle = parseChord(settingsModel.cycle);

    if (!cycle)
        return false;

    auto& mods = event.modifiers;
    auto key = event.keyCode;

    if (matchesChord(*cycle, key, mods.control, mods.alt, mods.shift, mods.command))
    {
        onCycleChord();
        return true;
    }

    auto reverse = getReverseCycleChord(*cycle);

    if (reverse
        && matchesChord(
            *reverse, key, mods.control, mods.alt, mods.shift, mods.command))
    {
        onReverseCycleChord();
        return true;
    }

    return false;
}

void PanelView::handleSwitcherKey(const Graphics::KeyEvent& event)
{
    using namespace Graphics;

    auto ctrl = event.modifiers.control;
    auto key = event.keyCode;
    auto quit = parseChord(settingsModel.quit);
    auto& mods = event.modifiers;

    auto favourite = parseChord(settingsModel.favourite);
    auto rename = parseChord(settingsModel.rename);

    if (rename
             && matchesChord(*rename, key, mods.control, mods.alt, mods.shift, mods.command))
    {
        if (auto title = onRenameStart())
        {
            renaming = Line {*title, (int) title->size()};
            renameAllSelected = !title->empty();
            root.switcher.list.setEditing(renaming, renameAllSelected);
        }
    }
    else if (quit && matchesChord(*quit, key, mods.control, mods.alt, mods.shift, mods.command))
        onQuitSelected();
    else if (favourite
             && matchesChord(*favourite, key, mods.control, mods.alt, mods.shift, mods.command))
        onToggleFavourite();
    else if (editQuery(event))
        return;
    else if (ctrl && key == KeyCode::N)
        onMove(1);
    else if (ctrl && key == KeyCode::P)
        onMove(-1);
    else
        ComponentHost::keyDown(event);
}
} // namespace rudder
