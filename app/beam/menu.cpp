#include "beam/menu.h"

#include "beam/control.h"
#include "beam/hud.h"
#include "beam/pixelart.h"
#include "beamstatus.h"
#include "streaming/session.h"

#include <Limelight.h>

#include <QFile>
#include <QFontDatabase>
#include <QImage>
#include <QPainter>
#include <QSvgRenderer>

#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

namespace {

// ------------------------------------------------------------------------------------- the look ---

// Sizes on a 1080-line screen, scaled with the window above that. Beam's pixel-arcade look (P22),
// as its app draws a menu: square boxes inside a hard dark outline, condensed capitals, a row that
// lifts to the selected colour under the cursor -- drawn larger than in Beam, to be read over a game
// from across a desk. The rows behave as the account menu's in Beam's top bar (P23): muted text that
// turns cream under the cursor, on the list's own colour; the session ends from a red pixel button
// like Beam's End session.
constexpr double kTile = 54, kMarkScale = 1, kEdgeMargin = 10, kDragSlop = 5;
constexpr double kGap = 12, kListWidth = 312, kSubWidth = 214, kPad = 6, kOutline = 3;
constexpr double kStatsH = 56, kRowH = 38, kEndH = 46, kIcon = 16.5, kText = 18, kLabel = 13;
constexpr double kInset = 10;       // from a row's edge to its icon, and from its value to the edge
constexpr double kTracking = 0.08;  // letter spacing, in ems: Beam's `label-caps`

// Beam's palette (desktop/src/index.css), the colours it uses here.
const QColor kOutlineColour(0x05, 0x06, 0x0c);  // --outline: every box's hard edge
const QColor kButton(0x11, 0x11, 0x10);          // --card: the button
const QColor kSelected(0x2a, 0x29, 0x27);        // --selected: pressed, open, or under the cursor
const QColor kPanel(0x1a, 0x19, 0x18);           // --popover: the lists
const QColor kBorder(0x2a, 0x29, 0x27);          // the rules inside a list
const QColor kForeground(0xf3, 0xe9, 0xd2);
const QColor kMuted(0xa8, 0xa3, 0x9a);
const QColor kFaint(0x6b, 0x66, 0x5e);
const QColor kAccent(0xff, 0xb3, 0x5c);          // the choice in use
const QColor kDanger(0xff, 0x5f, 0x6d);          // --destructive: End session's fill

// A pixel button's lip and top edge (`pixel-button`), and how much brighter one is under the cursor.
const QColor kLip(0x05, 0x06, 0x0c, 71);         // rgb(5 6 12 / 0.28)
const QColor kShine(0xff, 0xff, 0xff, 102);      // rgb(255 255 255 / 0.4)
constexpr int kHoverBrightness = 110;            // `hover:brightness-110`, in percent
constexpr double kLipH = 5, kPressedLipH = 2, kShineH = 3;

constexpr Uint32 kRefreshMs = 1000;  // the numbers, and the button's place after anything moved it

// The button in game mouse mode with input captured: the cursor is the game's there and cannot reach
// it, so it is drawn faded rather than taken away -- taking it away read as the button vanishing
// every time Ctrl+Alt+Shift+M went to game mode. Ctrl+Alt+Shift+B, or releasing the mouse with
// Ctrl+Alt+Shift+Z, makes it usable again.
constexpr double kFadedOpacity = 0.3;

// ----------------------------------------------------------------------------------- the rows ---

enum Item {
    ItemNone, ItemHide, ItemWindow, ItemSound, ItemCodec, ItemDecoder, ItemVsync, ItemMuteBg,
    ItemMouseMode, ItemLocks, ItemDisconnect,
    // In the smaller list beside it:
    ItemChoice,
};

enum Sub { SubNone, SubCodec, SubDecoder, SubVsync, SubLocks };

// The Decoder list's choices, in its order.
const StreamingPreferences::VideoDecoderSelection kDecoders[] = {
    StreamingPreferences::VDS_AUTO, StreamingPreferences::VDS_FORCE_HARDWARE, StreamingPreferences::VDS_FORCE_SOFTWARE};

struct Row {
    Item item;
    int choice;          // for ItemChoice: which one
    const char* icon;    // a file in res/menu, or nullptr
    QString label;
    QString value;       // shown at the right, muted
    bool opensSub;       // a chevron at the right
    bool enabled;
    bool on;             // a choice in use, or a lock that is on
    bool danger;
    QRect rect;          // in the renderer's pixels, from the screen's top left
};

enum Edge { EdgeTop, EdgeLeft, EdgeRight };

// --------------------------------------------------------------------------------- the state ---

Session* s_Session = nullptr;
SDL_TimerID s_Timer = 0;
Edge s_Edge = EdgeTop;
double s_Along = 0.5;            // where along its edge, 0 to 1
bool s_Hidden = false;           // "Hide button", until the hotkey
bool s_Open = false;
Sub s_Sub = SubNone;
bool s_SavedCapture = false;     // the input as it was when the list opened
bool s_Pressing = false, s_Dragging = false;
QPoint s_PressAt;
QPoint s_DragAt;                 // the button's top left while it is dragged
Item s_PressedItem = ItemNone;
QPoint s_Mouse(-1, -1);
bool s_SwallowB = false, s_SwallowEscape = false;
bool s_Shown = false;

QRect s_Button, s_List, s_SubList;
std::vector<Row> s_Rows;         // the list's rows and, when one is open, the smaller list's
double s_K = 1;                  // the scale

std::vector<PixelArt::Cell> s_Mark;
QRect s_MarkCells;               // the cells the mark draws, in its grid
QString s_Family;

int px(double v) { return int(std::lround(v * s_K)); }

QImage icon(const char* name, const QColor& colour, int size)
{
    static std::map<QString, QImage> cache;
    const QString key = QString("%1/%2/%3").arg(name).arg(colour.rgba()).arg(size);
    auto found = cache.find(key);
    if (found != cache.end()) {
        return found->second;
    }

    QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QFile file(QString(":/res/menu/%1.svg").arg(name));
    if (file.open(QIODevice::ReadOnly)) {
        // Tabler's outline icons, coloured here and drawn at Beam's stroke weight.
        QByteArray svg = file.readAll();
        svg.replace("currentColor", colour.name().toUtf8());
        svg.replace("stroke-width=\"2\"", "stroke-width=\"2.25\"");
        QSvgRenderer renderer(svg);
        QPainter painter(&image);
        renderer.render(&painter);
    }
    cache[key] = image;
    return image;
}

// Barlow Condensed Bold in capitals, the one face Beam's labels use.
QFont font(double size)
{
    QFont f(s_Family);
    f.setPixelSize(std::max(1, px(size)));
    f.setWeight(QFont::Bold);
    f.setCapitalization(QFont::AllUppercase);
    f.setLetterSpacing(QFont::AbsoluteSpacing, size * kTracking * s_K);
    f.setHintingPreference(QFont::PreferNoHinting);
    return f;
}

// A box as Beam's `pixel-border` draws one: filled and square, with a hard outline along each side
// that stops short of the corners, so the corners read as cut.
void pixelBox(QPainter& p, const QRect& r, const QColor& fill)
{
    const int o = px(kOutline);
    p.fillRect(r, fill);
    p.fillRect(r.left(), r.top() - o, r.width(), o, kOutlineColour);
    p.fillRect(r.left(), r.bottom() + 1, r.width(), o, kOutlineColour);
    p.fillRect(r.left() - o, r.top(), o, r.height(), kOutlineColour);
    p.fillRect(r.right() + 1, r.top(), o, r.height(), kOutlineColour);
}

void windowPixels(int& w, int& h)
{
    SDL_GetWindowSizeInPixels(BeamSessionControl::window(s_Session), &w, &h);
}

// A mouse position from SDL's window units into the renderer's pixels.
QPoint toPixels(int x, int y)
{
    int pw, ph, w, h;
    SDL_GetWindowSize(BeamSessionControl::window(s_Session), &w, &h);
    windowPixels(pw, ph);
    return QPoint(w > 0 ? x * pw / w : x, h > 0 ? y * ph / h : y);
}

// Whether the button can be used: the cursor reaches it in desktop mouse mode, with input released,
// or with the list open.
bool buttonUsable()
{
    if (s_Hidden) {
        return false;
    }
    return s_Open || BeamSessionControl::mouseModeDesktop(s_Session) || !BeamSessionControl::captureActive(s_Session);
}

// Whether the button is on screen at all: always, unless "Hide button" took it away. When it cannot
// be used it is drawn faded (`kFadedOpacity`).
bool buttonShown()
{
    return !s_Hidden;
}

QString codecInUse()
{
    const int format = BeamSessionControl::videoFormat(s_Session);
    if (format & VIDEO_FORMAT_MASK_AV1) return "AV1";
    if (format & VIDEO_FORMAT_MASK_H265) return "HEVC";
    if (format & VIDEO_FORMAT_MASK_H264) return "H.264";
    return "—";
}

QString decoderName(StreamingPreferences::VideoDecoderSelection d)
{
    return d == StreamingPreferences::VDS_FORCE_HARDWARE ? "Hardware"
         : d == StreamingPreferences::VDS_FORCE_SOFTWARE ? "Software" : "Auto";
}

int vsyncChoice()
{
    return !BeamSessionControl::vsync(s_Session) ? 0 : BeamSessionControl::framePacing(s_Session) ? 2 : 1;
}

QString vsyncName(int choice)
{
    return choice == 0 ? "Off" : choice == 1 ? "On" : "On + pacing";
}

QString onOff(bool on) { return on ? "On" : "Off"; }

// --------------------------------------------------------------------------------- the layout ---

void layout()
{
    int w, h;
    windowPixels(w, h);
    s_K = std::max(1.0, h / 1080.0);

    // The button, on its edge -- or under the cursor while it is dragged.
    const int tile = px(kTile), margin = px(kEdgeMargin);
    QPoint at;
    if (s_Dragging) {
        at = s_DragAt;
    }
    else if (s_Edge == EdgeTop) {
        at = QPoint(margin + int(s_Along * (w - tile - 2 * margin)), margin);
    }
    else {
        at = QPoint(s_Edge == EdgeLeft ? margin : w - tile - margin, margin + int(s_Along * (h - tile - 2 * margin)));
    }
    s_Button = QRect(at, QSize(tile, tile));

    s_Rows.clear();
    s_List = s_SubList = QRect();
    if (!s_Open) {
        return;
    }

    // The list's rows, top to bottom.
    const bool desktop = BeamSessionControl::mouseModeDesktop(s_Session);
    const bool mouseLock = BeamSessionControl::mouseLocked(s_Session);
    const bool keyboardLock = BeamSessionControl::keyboardLocked(s_Session);
    const QString locks = mouseLock && keyboardLock ? "Both" : mouseLock ? "Mouse" : keyboardLock ? "Keyboard" : "None";
    std::vector<Row> rows = {
        {ItemHide, 0, "eye-off", "Hide button", "", false, true, false, false, {}},
        {ItemWindow, 0, "app-window", "Window", BeamSessionControl::isFullScreen(s_Session) ? "Full screen" : "Windowed", false, true, false, false, {}},
        {ItemSound, 0, BeamSessionControl::soundOff() ? "volume-off" : "volume", "Sound", onOff(!BeamSessionControl::soundOff()), false, true, false, false, {}},
        {ItemCodec, 0, "movie", "Codec", codecInUse(), true, true, false, false, {}},
        {ItemDecoder, 0, "cpu", "Decoder", decoderName(BeamSessionControl::decoder(s_Session)), true, true, false, false, {}},
        {ItemVsync, 0, "wave-sine", "V-Sync", vsyncName(vsyncChoice()), true, true, false, false, {}},
        {ItemMuteBg, 0, "ear-off", "Mute when not in front", onOff(BeamSessionControl::muteInBackground(s_Session)), false, true, false, false, {}},
        {ItemMouseMode, 0, "mouse", "Mouse mode", desktop ? "Desktop" : "Game", false, true, false, false, {}},
        {ItemLocks, 0, "lock", "Input locks", locks, true, true, false, false, {}},
        {ItemDisconnect, 0, nullptr, "End session", "", false, true, false, true, {}},
    };

    const int listW = px(kListWidth), pad = px(kPad), rowH = px(kRowH);
    // The rows, a gap and a rule before End session (a taller button), another before the numbers.
    const int endH = px(kEndH);
    const int listH = pad + int(rows.size() - 1) * rowH + pad * 2 + endH + pad * 2 + px(kStatsH) + pad;
    const int gap = px(kGap);
    QPoint listAt;
    if (s_Edge == EdgeTop && !s_Dragging) {
        listAt = QPoint(std::clamp(s_Button.center().x() - listW / 2, margin, std::max(margin, w - listW - margin)),
                        s_Button.bottom() + 1 + gap);
    }
    else {
        const bool rightOfButton = s_Button.center().x() < w / 2;
        listAt = QPoint(rightOfButton ? s_Button.right() + 1 + gap : s_Button.left() - gap - listW,
                        std::clamp(s_Button.top(), margin, std::max(margin, h - listH - margin)));
    }
    s_List = QRect(listAt, QSize(listW, listH));

    // The rows from the top; a gap before End session, under its own rule. Its outline is drawn
    // outside it, so it sits that much further in than the rows.
    int y = s_List.top() + pad;
    for (Row& row : rows) {
        if (row.item == ItemDisconnect) {
            y += pad * 2;
            const int o = px(kOutline);
            row.rect = QRect(s_List.left() + pad + o, y, listW - 2 * pad - 2 * o, endH);
            y += endH;
        }
        else {
            row.rect = QRect(s_List.left() + pad, y, listW - 2 * pad, rowH);
            y += rowH;
        }
        s_Rows.push_back(row);
    }

    if (s_Sub == SubNone) {
        return;
    }

    // The smaller list, beside the row that opened it.
    std::vector<Row> subRows;
    const Item opener = s_Sub == SubCodec ? ItemCodec : s_Sub == SubDecoder ? ItemDecoder
                      : s_Sub == SubVsync ? ItemVsync : ItemLocks;
    if (s_Sub == SubCodec) {
        // Changing the codec restarts the stream; until Beam can do that, the choices are shown only.
        const QString inUse = codecInUse();
        int i = 0;
        for (const char* name : {"H.264", "HEVC", "AV1"}) {
            subRows.push_back({ItemChoice, i++, nullptr, name, "", false, false, inUse == name, false, {}});
        }
    }
    else if (s_Sub == SubDecoder) {
        const auto current = BeamSessionControl::decoder(s_Session);
        int i = 0;
        for (const auto decoder : kDecoders) {
            subRows.push_back({ItemChoice, i++, nullptr, decoderName(decoder), "", false, true, current == decoder, false, {}});
        }
    }
    else if (s_Sub == SubVsync) {
        for (int i = 0; i < 3; i++) {
            subRows.push_back({ItemChoice, i, nullptr, vsyncName(i), "", false, true, vsyncChoice() == i, false, {}});
        }
    }
    else {
        subRows.push_back({ItemChoice, 0, "mouse", "Mouse lock", "", false, true, mouseLock, false, {}});
        subRows.push_back({ItemChoice, 1, "keyboard", "Keyboard lock", "", false, true, keyboardLock, false, {}});
    }

    QRect openerRect;
    for (const Row& row : s_Rows) {
        if (row.item == opener) openerRect = row.rect;
    }
    const int subW = px(kSubWidth);
    const int subH = 2 * pad + int(subRows.size()) * rowH;
    const bool roomRight = s_List.right() + 1 + gap + subW <= w - margin;
    const int subX = roomRight ? s_List.right() + 1 + gap : s_List.left() - gap - subW;
    const int subY = std::clamp(openerRect.top() - pad, margin, std::max(margin, h - subH - margin));
    s_SubList = QRect(subX, subY, subW, subH);
    y = subY + pad;
    for (Row& row : subRows) {
        row.rect = QRect(subX + pad, y, subW - 2 * pad, rowH);
        y += rowH;
        s_Rows.push_back(row);
    }
}

// ----------------------------------------------------------------------------------- drawing ---

void drawPanel(QPainter& p, const QRect& r)
{
    pixelBox(p, r, kPanel);
}

QColor brighter(const QColor& c, int percent)
{
    return QColor(std::min(255, c.red() * percent / 100), std::min(255, c.green() * percent / 100),
                  std::min(255, c.blue() * percent / 100), c.alpha());
}

// End session, as Beam's button of that name draws it: red, a hard outline, a dark lip at the bottom
// and a light edge at the top, brighter under the cursor; pressed, it moves down by the lip it loses.
void drawEndButton(QPainter& p, const Row& row, bool hovered)
{
    const bool pressed = hovered && s_Pressing && s_PressedItem == row.item;
    const QRect r = pressed ? row.rect.translated(0, px(kLipH - kPressedLipH)) : row.rect;
    pixelBox(p, r, hovered ? brighter(kDanger, kHoverBrightness) : kDanger);
    const int lip = px(pressed ? kPressedLipH : kLipH);
    p.fillRect(r.left(), r.bottom() + 1 - lip, r.width(), lip, kLip);
    if (!pressed) {
        p.fillRect(r.left(), r.top(), r.width(), px(kShineH), kShine);
    }
    p.setFont(font(kText));
    p.setPen(kOutlineColour);
    p.drawText(r.adjusted(0, 0, 0, -lip), Qt::AlignCenter, row.label);
}

void drawRow(QPainter& p, const Row& row, bool hovered)
{
    if (row.danger) {
        drawEndButton(p, row, hovered);
        return;
    }
    const QRect r = row.rect;

    // Colour, as the account menu's rows: muted, cream under the cursor; faint for a choice not
    // available or a lock that is off. The row's own fill is the list's, so only the text lights.
    const bool isLock = row.item == ItemChoice && s_Sub == SubLocks;
    QColor text = (!row.enabled || (isLock && !row.on)) ? kFaint : hovered ? kForeground : kMuted;

    int x = r.left() + px(kInset);
    if (row.icon) {
        const int size = px(kIcon);
        p.drawImage(QPoint(x, r.top() + (r.height() - size) / 2), icon(row.icon, text, size));
        x += size + px(kInset);
    }
    p.setFont(font(kText));
    p.setPen(text);
    p.drawText(QRect(x, r.top(), r.right() - x, r.height()), Qt::AlignVCenter | Qt::AlignLeft, row.label);

    // At the right: the value and a chevron, or the check of the choice in use.
    int right = r.right() - px(kInset);
    if (row.opensSub) {
        const int size = px(kIcon);
        p.drawImage(QPoint(right - size, r.top() + (r.height() - size) / 2), icon("chevron-right", kMuted, size));
        right -= size + px(6);
    }
    if (row.item == ItemChoice && !isLock && row.on) {
        const int size = px(kIcon);
        p.drawImage(QPoint(right - size, r.top() + (r.height() - size) / 2), icon("check", kAccent, size));
    }
    if (!row.value.isEmpty()) {
        p.setPen(kMuted);
        p.drawText(QRect(x, r.top(), right - x, r.height()), Qt::AlignVCenter | Qt::AlignRight, row.value);
    }
}

void drawNumbers(QPainter& p)
{
    int ping;
    double encodeMs, decodeMs;
    BeamHud::latest(ping, encodeMs, decodeMs);
    const QString values[] = {
        ping >= 0 ? QString("%1 ms").arg(ping) : "—",
        encodeMs >= 0 ? QString("%1 ms").arg(encodeMs, 0, 'f', 1) : "—",
        decodeMs >= 0 ? QString("%1 ms").arg(decodeMs, 0, 'f', 1) : "—",
    };
    const char* labels[] = {"PING", "ENCODE", "DECODE"};

    const int pad = px(kPad);
    const int top = s_List.bottom() + 1 - pad - px(kStatsH);  // the numbers sit at the bottom
    const int colW = (s_List.width() - 2 * pad) / 3;
    for (int i = 0; i < 3; i++) {
        const QRect col(s_List.left() + pad + i * colW + px(kInset), top, colW - px(kInset), px(kStatsH));
        p.setFont(font(kLabel));
        p.setPen(kMuted);
        p.drawText(QRect(col.left(), col.top(), col.width(), col.height() / 2), Qt::AlignLeft | Qt::AlignBottom, labels[i]);
        p.setFont(font(kText + 4));
        p.setPen(kForeground);
        p.drawText(QRect(col.left(), col.top() + col.height() / 2 + px(2), col.width(), col.height() / 2), Qt::AlignLeft | Qt::AlignTop, values[i]);
    }

    // A rule above the numbers, and one above End session: two pixels, square.
    const int rule = std::max(1, px(2));
    p.fillRect(s_List.left() + pad, top - pad, s_List.width() - 2 * pad, rule, kBorder);
    for (const Row& row : s_Rows) {
        if (row.item == ItemDisconnect) {
            p.fillRect(s_List.left() + pad, row.rect.top() - pad - px(kOutline), s_List.width() - 2 * pad, rule, kBorder);
        }
    }
}

void drawButton(QPainter& p)
{
    // Faded while the cursor cannot reach it, and never lit: in game mode the last cursor position
    // is stale, so it would light the button as hovered for no reason.
    const bool usable = buttonUsable();
    p.save();
    if (!usable) {
        p.setOpacity(kFadedOpacity);
    }

    pixelBox(p, s_Button, s_Open || (usable && s_Button.contains(s_Mouse)) ? kSelected : kButton);

    // Beam's mark, the cells it draws, at a whole multiple of its grid -- once on a 1080-line screen,
    // as Beam's own top bar draws it -- so every pixel is the same size and none blurs.
    const QRect cells = s_MarkCells;
    const int scale = std::max(1, int(std::lround(kMarkScale * s_K)));
    auto edge = [scale](int cell) { return int(std::lround(cell * scale)); };
    const int x0 = s_Button.left() + (s_Button.width() - (edge(cells.right() + 1) - edge(cells.left()))) / 2 - edge(cells.left());
    const int y0 = s_Button.top() + (s_Button.height() - (edge(cells.bottom() + 1) - edge(cells.top()))) / 2 - edge(cells.top());
    p.setRenderHint(QPainter::Antialiasing, false);
    for (const PixelArt::Cell& c : s_Mark) {
        p.fillRect(x0 + edge(c.x), y0 + edge(c.y), edge(c.x + c.w) - edge(c.x), edge(c.y + c.h) - edge(c.y), QColor(c.r, c.g, c.b));
    }
    p.restore();
}

void redraw()
{
    if (s_Session == nullptr) {
        return;
    }
    Overlay::OverlayManager& overlays = s_Session->getOverlayManager();
    if (!buttonShown() && !s_Open) {
        if (s_Shown) {
            overlays.setOverlaySurface(Overlay::OverlayBeamMenu, nullptr);
            s_Shown = false;
        }
        return;
    }

    layout();
    QRect box = s_Button;
    if (s_Open) {
        box = box.united(s_List);
        if (!s_SubList.isNull()) box = box.united(s_SubList);
    }
    // Room for the outline every box draws outside itself (`pixelBox`).
    const int outline = px(kOutline);
    box.adjust(-outline, -outline, outline, outline);

    QImage image(box.size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    {
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::TextAntialiasing, true);
        p.translate(-box.topLeft());
        drawButton(p);
        if (s_Open) {
            drawPanel(p, s_List);
            drawNumbers(p);
            if (!s_SubList.isNull()) {
                drawPanel(p, s_SubList);
            }
            for (const Row& row : s_Rows) {
                drawRow(p, row, row.rect.contains(s_Mouse));
            }
        }
    }

    // The renderers take straight alpha, as SDL_ttf's surfaces have it.
    const QImage straight = image.convertToFormat(QImage::Format_ARGB32);
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, straight.width(), straight.height(), 32, SDL_PIXELFORMAT_ARGB8888);
    if (surface == nullptr) {
        return;
    }
    for (int y = 0; y < straight.height(); y++) {
        memcpy((Uint8*)surface->pixels + y * surface->pitch, straight.constScanLine(y), straight.width() * 4);
    }
    overlays.setOverlayPosition(Overlay::OverlayBeamMenu, box.left(), box.top());
    overlays.setOverlaySurface(Overlay::OverlayBeamMenu, surface);
    s_Shown = true;
}

// ----------------------------------------------------------------------------------- actions ---

void openList()
{
    if (s_Open) {
        return;
    }
    s_Open = true;
    s_Hidden = false;
    s_Sub = SubNone;
    // The mouse and keyboard are this PC's while the list is open; given back as they were.
    s_SavedCapture = BeamSessionControl::captureActive(s_Session);
    BeamSessionControl::setCapture(s_Session, false);
    BeamSessionControl::raiseKeys(s_Session);
    BeamStatus::state("menu", "open");
}

void closeList()
{
    if (!s_Open) {
        return;
    }
    s_Open = false;
    s_Sub = SubNone;
    if (s_SavedCapture) {
        BeamSessionControl::setCapture(s_Session, true);
    }
    BeamStatus::state("menu", "closed");
}

void toggleSub(Sub sub)
{
    s_Sub = s_Sub == sub ? SubNone : sub;
}

void activate(const Row& row)
{
    Session* s = s_Session;
    switch (row.item) {
    case ItemHide:
        s_Hidden = true;
        closeList();
        BeamStatus::state("button", "hidden");
        break;
    case ItemWindow:      BeamSessionControl::setFullScreen(s, !BeamSessionControl::isFullScreen(s)); break;
    case ItemSound:       BeamSessionControl::setSound(BeamSessionControl::soundOff()); break;
    case ItemCodec:       toggleSub(SubCodec); break;
    case ItemDecoder:     toggleSub(SubDecoder); break;
    case ItemVsync:       toggleSub(SubVsync); break;
    case ItemMuteBg:      BeamSessionControl::setMuteInBackground(s, !BeamSessionControl::muteInBackground(s)); break;
    case ItemMouseMode:   BeamSessionControl::setMouseMode(s, !BeamSessionControl::mouseModeDesktop(s)); break;
    case ItemLocks:       toggleSub(SubLocks); break;
    case ItemDisconnect:
        s_SavedCapture = false;
        closeList();
        BeamSessionControl::disconnect();
        break;
    case ItemChoice:
        if (s_Sub == SubDecoder) {
            BeamSessionControl::setDecoder(s, kDecoders[row.choice]);
        }
        else if (s_Sub == SubVsync) {
            BeamSessionControl::setVsync(s, row.choice > 0, row.choice == 2);
        }
        else if (s_Sub == SubLocks) {
            if (row.choice == 0) BeamSessionControl::setMouseLock(s, !BeamSessionControl::mouseLocked(s));
            else BeamSessionControl::setKeyboardLock(s, !BeamSessionControl::keyboardLocked(s));
        }
        break;
    case ItemNone:
        break;
    }
}

const Row* rowAt(const QPoint& at)
{
    for (const Row& row : s_Rows) {
        if (row.rect.contains(at)) return &row;
    }
    return nullptr;
}

// Where a dragged button settles: the nearest of the top, left and right edges.
void snap()
{
    int w, h;
    windowPixels(w, h);
    const int tile = px(kTile), margin = px(kEdgeMargin);
    const QPoint c = s_Button.center();
    const int toTop = c.y(), toLeft = c.x(), toRight = w - c.x();
    if (toTop <= toLeft && toTop <= toRight) {
        s_Edge = EdgeTop;
        s_Along = std::clamp(double(s_Button.left() - margin) / std::max(1, w - tile - 2 * margin), 0.0, 1.0);
    }
    else {
        s_Edge = toLeft < toRight ? EdgeLeft : EdgeRight;
        s_Along = std::clamp(double(s_Button.top() - margin) / std::max(1, h - tile - 2 * margin), 0.0, 1.0);
    }
    BeamStatus::state("button", s_Edge == EdgeTop ? "top" : s_Edge == EdgeLeft ? "left" : "right");
}

Uint32 postRefresh(Uint32 interval, void*)
{
    SDL_Event event = {};
    event.type = SDL_USEREVENT;
    event.user.code = BeamMenu::kRedrawCode;
    SDL_PushEvent(&event);
    return interval;
}

// Any Ctrl+Alt+Shift combination: the mouse mode (M) and capture (Z) ones change whether the button
// can be used, and they are handled after this sees the key -- so a redraw is queued behind them.
bool isCombo(const SDL_KeyboardEvent& key)
{
    const Uint16 mods = key.keysym.mod;
    return (mods & KMOD_CTRL) && (mods & KMOD_ALT) && (mods & KMOD_SHIFT);
}

// Ctrl+Alt+Shift+B: the list, open or closed, whatever the button's state.
bool isHotkey(const SDL_KeyboardEvent& key)
{
    return key.keysym.sym == SDLK_b && isCombo(key);
}

} // namespace

namespace BeamMenu
{

void begin(Session* session)
{
    s_Session = session;
    if (s_Family.isEmpty()) {
        const int id = QFontDatabase::addApplicationFont(":/res/menu/BarlowCondensed-Bold.ttf");
        const QStringList families = QFontDatabase::applicationFontFamilies(id);
        s_Family = families.isEmpty() ? QString("Segoe UI") : families.first();
        s_Mark = PixelArt::load(":/res/menu/beam-mark.svg");
        for (const PixelArt::Cell& c : s_Mark) {
            s_MarkCells = s_MarkCells.united(QRect(c.x, c.y, c.w, c.h));
        }
    }
    if (s_Timer == 0) {
        s_Timer = SDL_AddTimer(kRefreshMs, postRefresh, nullptr);
    }
    // The cursor from the first moment, so the button can be reached.
    BeamSessionControl::showCursor(session);
    redraw();
}

void end()
{
    if (s_Timer != 0) {
        SDL_RemoveTimer(s_Timer);
        s_Timer = 0;
    }
    s_Open = false;
    s_Session = nullptr;
}

bool handleEvent(Session* session, const SDL_Event& event)
{
    if (s_Session == nullptr || session != s_Session) {
        return false;
    }

    switch (event.type) {
    case SDL_USEREVENT:
        if (event.user.code != kRedrawCode) {
            return false;
        }
        redraw();
        return true;

    case SDL_KEYDOWN:
        if (isCombo(event.key) && !event.key.repeat) {
            postRefresh(0, nullptr);
        }
        if (isHotkey(event.key)) {
            if (!event.key.repeat) {
                if (s_Open) closeList(); else openList();
                redraw();
            }
            s_SwallowB = true;
            return true;
        }
        if (s_Open && event.key.keysym.sym == SDLK_ESCAPE) {
            closeList();
            redraw();
            s_SwallowEscape = true;
            return true;
        }
        return false;

    case SDL_KEYUP:
        if (s_SwallowB && event.key.keysym.sym == SDLK_b) {
            s_SwallowB = false;
            return true;
        }
        if (s_SwallowEscape && event.key.keysym.sym == SDLK_ESCAPE) {
            s_SwallowEscape = false;
            return true;
        }
        return false;

    case SDL_WINDOWEVENT:
        if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST && s_Open) {
            closeList();
            redraw();
        }
        return false;

    case SDL_MOUSEMOTION: {
        const QPoint at = toPixels(event.motion.x, event.motion.y);
        const QPoint was = s_Mouse;
        s_Mouse = at;
        if (s_Pressing && !s_Dragging && !s_Open && s_PressedItem == ItemNone &&
                (at - s_PressAt).manhattanLength() > px(kDragSlop)) {
            s_Dragging = true;
        }
        if (s_Dragging) {
            int w, h;
            windowPixels(w, h);
            const int tile = s_Button.width();
            s_DragAt = QPoint(std::clamp(at.x() - tile / 2, 0, std::max(0, w - tile)),
                              std::clamp(at.y() - tile / 2, 0, std::max(0, h - tile)));
            redraw();
            return true;
        }
        if (s_Open) {
            // Repainted only when what is under the cursor changes.
            const Row* now = rowAt(at);
            const Row* before = rowAt(was);
            if (now != before || s_Button.contains(at) != s_Button.contains(was)) {
                redraw();
            }
            return true;
        }
        if (buttonUsable() && s_Button.contains(at) != s_Button.contains(was)) {
            redraw();
        }
        return s_Pressing;
    }

    case SDL_MOUSEBUTTONDOWN: {
        const QPoint at = toPixels(event.button.x, event.button.y);
        s_Mouse = at;
        const bool onButton = buttonUsable() && s_Button.contains(at);
        if (!s_Open && !onButton) {
            return false;
        }
        if (event.button.button == SDL_BUTTON_LEFT) {
            s_Pressing = true;
            s_PressAt = at;
            const Row* row = onButton ? nullptr : rowAt(at);
            s_PressedItem = onButton ? ItemNone : row ? row->item : ItemNone;
            if (s_PressedItem == ItemDisconnect) {
                redraw();  // End session shows itself pressed
            }
            if (!onButton && row == nullptr && !s_List.contains(at) && !s_SubList.contains(at)) {
                // A press outside the list closes it, and goes no further.
                s_Pressing = false;
                closeList();
                redraw();
            }
        }
        return true;
    }

    case SDL_MOUSEBUTTONUP: {
        if (!s_Pressing) {
            return s_Open;
        }
        const QPoint at = toPixels(event.button.x, event.button.y);
        s_Pressing = false;
        if (event.button.button != SDL_BUTTON_LEFT) {
            return true;
        }
        if (s_Dragging) {
            // From where it was let go: the last redraw put the button there.
            snap();
            s_Dragging = false;
        }
        else if (s_Button.contains(at) && s_Button.contains(s_PressAt)) {
            if (s_Open) closeList(); else openList();
        }
        else if (const Row* row = rowAt(at)) {
            if (row->enabled && row->item == s_PressedItem) {
                activate(*row);
            }
        }
        redraw();
        return true;
    }

    case SDL_MOUSEWHEEL:
        return s_Open;

    default:
        return false;
    }
}

}
