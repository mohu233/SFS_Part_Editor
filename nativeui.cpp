#include "nativeui.h"

#include <QApplication>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QSvgRenderer>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
// Original 12.15.10 line art, rendered at high resolution for scaled desktops.
const QHash<QString, QByteArray> symbols = {
    {"brand", R"svg(<path d="M3 8V3h5m8 0h5v5m0 8v5h-5m-8 0H3v-5M12 3v18M8.5 16v-5l3.5-4 3.5 4v5z"/>)svg"},
    {"select", R"svg(<path d="M6 3.5v15l4-4 3.1 6 2.8-1.5-3-5.6h5.8z"/>)svg"},
    {"box-select", R"svg(<path d="M4 8V4h4m8 0h4v4m0 8v4h-4m-8 0H4v-4m7 4h2m-2-16h2M4 11v2m16-2v2"/>)svg"},
    {"group", R"svg(<path d="M4 8V4h4m8 0h4v4m0 8v4h-4m-8 0H4v-4"/><path d="M8 8h5v5H8zm5 3h3v5h-5v-3"/>)svg"},
    {"component", R"svg(<path d="m12 3 8 4.5v9L12 21l-8-4.5v-9zm0 9 8-4.5M12 12v9M4 7.5l8 4.5m-4-6.75 8 4.5"/>)svg"},
    {"station", R"svg(<path d="M12 3v18M4 12h16M5.5 10.5v3m13-3v3"/><circle cx="12" cy="12" r="2.5"/>)svg"},
    {"rect", R"svg(<rect x="4" y="5" width="16" height="14" rx="1"/>)svg"},
    {"solar", R"svg(<path d="M9 9h6v6H9zM2 5h5v14H2zM17 5h5v14h-5zM7 12h2m6 0h2M2 12h5m10 0h5"/>)svg"},
    {"circle", R"svg(<circle cx="12" cy="12" r="8"/>)svg"},
    {"line", R"svg(<path d="m5 19 14-14"/><circle cx="5" cy="19" r="1"/><circle cx="19" cy="5" r="1"/>)svg"},
    {"measure", R"svg(<path d="m3.5 15 11.6-11.6 5.5 5.5L9 20.5zM8.2 10.5l2.1 2.1m1-5.2 2.2 2.2m1-5.2 2.1 2.1"/>)svg"},
    {"pan", R"svg(<path d="M8 12V6a1.4 1.4 0 0 1 2.8 0v5-7a1.4 1.4 0 0 1 2.8 0v7-5a1.4 1.4 0 0 1 2.8 0v6-3a1.4 1.4 0 0 1 2.8 0v6.3a6 6 0 0 1-6 6H12c-2 0-3.3-1-4.6-2.5l-3.2-3.9a1.4 1.4 0 0 1 2.1-1.8l1.7 1.6z"/>)svg"},
    {"grid", R"svg(<path d="M4 4h16v16H4zM4 9.3h16M4 14.7h16M9.3 4v16m5.4-16v16"/>)svg"},
    {"snap", R"svg(<path d="M5 4h4v9a3 3 0 0 0 6 0V4h4v9a7 7 0 0 1-14 0zm0 5h4m6 0h4"/>)svg"},
    {"collision", R"svg(<path d="m7 5 10-1 3 10-6 6-9-4z"/><path d="M7 5h.01M17 4h.01M20 14h.01M14 20h.01M5 16h.01" stroke-width="3"/>)svg"},
    {"connect", R"svg(<path d="m9 15 6-6m-3 8-2 2a3.54 3.54 0 0 1-5-5l3-3a3.54 3.54 0 0 1 5 0m-2 2a3.54 3.54 0 0 0 5 0l3-3a3.54 3.54 0 0 0-5-5l-2 2"/>)svg"},
    {"reference", R"svg(<path d="M4 5h16v14H4zM4 16l5-5 4 4 3-3 4 4"/><circle cx="15.5" cy="9" r="1.4"/>)svg"},
    {"symmetry", R"svg(<path d="M12 3v3m0 3v2m0 2v2m0 3v3M8 6 3 12l5 6zm8 0 5 6-5 6z"/>)svg"},
    {"plus", R"svg(<path d="M12 5v14M5 12h14"/>)svg"},
    {"minus", R"svg(<path d="M5 12h14"/>)svg"},
    {"fit", R"svg(<path d="M8 4H4v4m12-4h4v4M4 16v4h4m12-4v4h-4"/><path d="M9 12h6m-3-3v6"/>)svg"},
    {"up", R"svg(<path d="M12 20V4m-5 5 5-5 5 5"/>)svg"},
    {"down", R"svg(<path d="M12 4v16m-5-5 5 5 5-5"/>)svg"},
    {"pin", R"svg(<path d="m14 3 7 7-2 2-2-1-3 3 1 3-2 2-8-8 2-2 3 1 3-3-1-2zm-4 13-6 5"/>)svg"},
    {"delete", R"svg(<path d="M4 7h16M9 7V4h6v3m3 0-1 13H7L6 7m4 4v5m4-5v5"/>)svg"},
    {"eye", R"svg(<path d="M2.5 12c2.4-4 5.6-6 9.5-6s7.1 2 9.5 6c-2.4 4-5.6 6-9.5 6s-7.1-2-9.5-6z"/><circle cx="12" cy="12" r="2.6"/>)svg"},
    {"eye-off", R"svg(<path d="m4 4 16 16m-5.1-2.4a10.4 10.4 0 0 1-2.9.4c-3.9 0-7.1-2-9.5-6 1.1-1.8 2.3-3.2 3.7-4.2m3-1.4A11 11 0 0 1 12 6c3.9 0 7.1 2 9.5 6a14.1 14.1 0 0 1-2.6 3.1m-5.1-5.1a2.6 2.6 0 0 0-3.6 3.6"/>)svg"},
    {"pencil", R"svg(<path d="m5 16-1 4 4-1L20 7l-3-3zm9-9 3 3"/>)svg"},
    {"open", R"svg(<path d="M4 19V6a1 1 0 0 1 1-1h5l2 2h6a1 1 0 0 1 1 1v2M4 19l2.5-9H21l-2.5 9z"/>)svg"},
    {"folder", R"svg(<path d="M3 7a2 2 0 0 1 2-2h5l2 2h7a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z"/>)svg"},
    {"save", R"svg(<path d="M5 4h12l2 2v14H5zM8 4v6h8V4M8 20v-7h8v7"/>)svg"},
    {"export", R"svg(<path d="M12 3v12m-4-4 4 4 4-4M4 16v4h16v-4"/>)svg"},
    {"undo", R"svg(<path d="M9 5 4 10l5 5m-5-5h10a5 5 0 0 1 0 10h-2"/>)svg"},
    {"redo", R"svg(<path d="m15 5 5 5-5 5m5-5H10a5 5 0 0 0 0 10h2"/>)svg"},
    {"reset", R"svg(<path d="M4 8a8 8 0 1 1 0 8M4 4v4h4"/>)svg"},
    {"profile", R"svg(<path d="M12 3v18m-5-3-2-5 2-5 3-3h4l3 3 2 5-2 5z"/>)svg"},
    {"layers", R"svg(<path d="m4 9 8-5 8 5-8 5zm0 4 8 5 8-5m-16 4 8 5 8-5"/>)svg"},
    {"image", R"svg(<path d="M4 5h16v14H4zM4 16l5-5 4 4 3-3 4 4"/><circle cx="15" cy="9" r="1"/>)svg"},
    {"brush", R"svg(<path d="m10 14 8-10 2-1 1 1-1 2-8 10m-2-2 2 2m-2-2c-5-2-4 5-7 6 4 1 9 1 9-4"/>)svg"},
    {"sliders", R"svg(<path d="M5 6h5m4 0h5M5 12h10m4 0h0M5 18h2m4 0h8"/><circle cx="12" cy="6" r="2"/><circle cx="17" cy="12" r="2"/><circle cx="9" cy="18" r="2"/>)svg"},
    {"material", R"svg(<circle cx="12" cy="12" r="8"/><path d="M12 4a8 8 0 0 0 0 16c-2-4-2-12 0-16Zm0 0a8 8 0 0 1 0 16"/>)svg"},
    {"chevron", R"svg(<path d="m7 10 5 5 5-5"/>)svg"},
    {"right", R"svg(<path d="m9 7 5 5-5 5"/>)svg"},
    {"more", R"svg(<path d="M5 12h.1M12 12h.1M19 12h.1" stroke-width="3"/>)svg"},
};

QString sectionSymbol(const QString &name)
{
    static const QHash<QString, QString> icons = {
        {"assemblySection", "component"}, {"layerSection", "profile"}, {"decalsSection", "layers"},
        {"assemblyConnectionsSection", "line"}, {"gameModulesSection", "component"},
        {"actionsSection", "layers"}, {"recoverySection", "connect"}, {"materialSection", "material"},
        {"referenceSection", "reference"}, {"symmetrySection", "symmetry"}, {"brushSection", "brush"},
        {"profileSection", "station"}
    };
    return icons.value(name, "sliders");
}

class SectionHeader final : public QObject
{
public:
    explicit SectionHeader(QGroupBox *box) : QObject(box), section(box),
        symbol(NativeUi::icon(sectionSymbol(box->objectName()), QColor("#91a9ba")))
    {
        if (box->objectName() == "assemblySection")
            actions = box->findChild<QWidget *>("assemblyHeaderActions");
        else if (box->objectName() == "layerSection")
            actions = box->findChild<QWidget *>("layerHeaderActions");
        if (actions) {
            actions->setParent(section);
            actions->show();
            connect(section, &QGroupBox::toggled, actions, &QWidget::setVisible);
        }
        section->installEventFilter(this);
    }

    static constexpr int height = 35;

private:
    bool eventFilter(QObject *target, QEvent *event) override
    {
        if (actions && event->type() == QEvent::Resize) {
            const int width = actions->sizeHint().width();
            actions->setGeometry(section->width() - width - 5, 1, width, height - 2);
        }
        if (event->type() == QEvent::Paint) {
            QPainter painter(section);
            painter.setRenderHint(QPainter::Antialiasing);
            const bool open = section->isChecked();
            const auto frame = QRectF(section->rect()).adjusted(.5, .5, -.5, -.5);
            painter.setPen(QColor(section->hasFocus() ? "#8bd3f6" : "#293e51"));
            painter.setBrush(QColor(open ? "#142233" : "#162637"));
            painter.drawRoundedRect(frame, 5, 5);
            if (open) {
                painter.setClipRect(QRect(1, 1, section->width() - 2, height - 1));
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor("#1a2d40"));
                painter.drawRoundedRect(frame, 5, 5);
                painter.setClipping(false);
                painter.setPen(QColor("#293e51"));
                painter.drawLine(1, height, section->width() - 2, height);
            }
            NativeUi::icon(open ? "chevron" : "right", QColor(open ? "#8bd3f6" : "#869eaf"))
                .paint(&painter, 6, 10, 15, 15);
            symbol.paint(&painter, 26, 9, 17, 17);
            QFont font = section->font();
            font.setPixelSize(12);
            font.setWeight(QFont::DemiBold);
            painter.setFont(font);
            painter.setPen(QColor("#edf4fa"));
            const int available = section->width() - 55 - (actions && open ? actions->width() : 0);
            const auto title = painter.fontMetrics().elidedText(section->title(), Qt::ElideRight, available);
            painter.drawText(QRect(48, 0, available, height), Qt::AlignVCenter | Qt::AlignLeft, title);
            const QString summary = section->property("summary").toString();
            const int left = 58 + painter.fontMetrics().horizontalAdvance(title);
            const int space = section->width() - left - 9;
            if (!summary.isEmpty() && space > 18 && !(actions && open)) {
                font.setPixelSize(11);
                font.setWeight(QFont::Normal);
                painter.setFont(font);
                painter.setPen(QColor("#91afc5"));
                painter.drawText(QRect(left, 0, space, height), Qt::AlignVCenter | Qt::AlignRight,
                                 painter.fontMetrics().elidedText(summary, Qt::ElideRight, space));
            }
            return true;
        }
        if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease) {
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() == Qt::LeftButton) {
                const bool inside = QRect(0, 0, section->width(), height).contains(mouse->position().toPoint());
                if (event->type() == QEvent::MouseButtonPress) {
                    pressed = inside;
                } else {
                    if (pressed && inside)
                        section->setChecked(!section->isChecked());
                    pressed = false;
                }
                return true;
            }
        }
        return QObject::eventFilter(target, event);
    }

    QGroupBox *section;
    QIcon symbol;
    QWidget *actions = nullptr;
    bool pressed = false;
};
}

QIcon NativeUi::icon(const QString &name, const QColor &color)
{
    static QHash<QString, QIcon> cache;
    const QString key = name + color.name();
    const auto found = cache.constFind(key);
    if (found != cache.cend())
        return found.value();
    const auto data = symbols.value(name);
    if (data.isEmpty())
        return {};
    const QByteArray svg = "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 24 24\" "
                           "fill=\"none\" stroke=\"" + color.name().toLatin1() +
                           "\" stroke-width=\"1.65\" stroke-linecap=\"round\" stroke-linejoin=\"round\">" +
                           data + "</svg>";
    QSvgRenderer renderer(svg);
    QPixmap pixmap(64, 64);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    renderer.render(&painter);
    painter.end();
    const QIcon result(pixmap);
    cache.insert(key, result);
    return result;
}

QWidget *NativeUi::identity(QTabWidget *tabs)
{
    auto *identity = new QWidget;
    identity->setObjectName("editorIdentity");
    identity->setStyleSheet(QStringLiteral(R"(
        QLabel#brandMark { background:#19334a; border:1px solid #365b73; border-radius:6px; }
        QLabel#editorTitle { font:600 14px "Microsoft YaHei UI"; color:#edf4fa; }
        QLabel#editorSubtitle { font:11px "Microsoft YaHei UI"; color:#91afc5; }
        QFrame#editorModes { background:#0e1c2a; border:1px solid #2c4256; border-radius:5px; }
        QFrame#editorModes QToolButton { border:1px solid transparent; border-radius:4px; background:transparent;
            padding:3px 9px; font:13px "Microsoft YaHei UI"; color:#abc0d1; }
        QFrame#editorModes QToolButton:hover { background:#233b50; }
        QFrame#editorModes QToolButton:checked { background:#1a374f; border-color:#315572; color:#b4e4fb; }
    )"));
    auto *layout = new QHBoxLayout(identity);
    layout->setContentsMargins(0, 0, 12, 0);
    layout->setSpacing(10);
    auto *mark = new QLabel;
    mark->setObjectName("brandMark");
    mark->setFixedSize(35, 35);
    mark->setAlignment(Qt::AlignCenter);
    mark->setPixmap(icon("brand", QColor("#8bd3f6")).pixmap(QSize(23, 23), tabs->devicePixelRatioF()));
    layout->addWidget(mark);
    auto *branding = new QWidget;
    branding->setObjectName("brandNames");
    auto *names = new QVBoxLayout(branding);
    names->setContentsMargins(0, 0, 0, 0);
    names->setSpacing(1);
    auto *title = new QLabel("零件贴图编辑器");
    title->setObjectName("editorTitle");
    names->addWidget(title);
    auto *subtitle = new QLabel("航天模拟器");
    subtitle->setObjectName("editorSubtitle");
    names->addWidget(subtitle);
    layout->addWidget(branding, 0, Qt::AlignVCenter);
    layout->addSpacing(12);
    auto *modes = new QFrame;
    modes->setObjectName("editorModes");
    auto *row = new QHBoxLayout(modes);
    row->setContentsMargins(3, 3, 3, 3);
    row->setSpacing(2);
    for (int i = 0; i < tabs->count(); ++i) {
        auto *button = new QToolButton;
        button->setText(tabs->tabText(i));
        button->setObjectName(i == 0 ? "modMode" : "blueprintMode");
        button->setCheckable(true);
        button->setAutoExclusive(true);
        button->setChecked(tabs->currentIndex() == i);
        QObject::connect(button, &QToolButton::clicked, tabs, [tabs, i] { tabs->setCurrentIndex(i); });
        QObject::connect(tabs, &QTabWidget::currentChanged, button, [button, i](int index) {
            if (index == i)
                button->setChecked(true);
        });
        row->addWidget(button);
    }
    layout->addWidget(modes, 0, Qt::AlignVCenter);
    return identity;
}

void NativeUi::installSection(QGroupBox *section, QSettings *settings)
{
    const QString key = "panels/" + section->objectName();
    const bool initiallyOpen = section->objectName() == "assemblySection" ||
                               section->objectName() == "layerSection" ||
                               section->objectName() == "propertiesSection";
    auto *content = new QWidget(section);
    content->setLayout(section->layout());
    content->layout()->setContentsMargins(8, 8, 8, 8);
    content->layout()->setSpacing(5);
    auto *layout = new QVBoxLayout(section);
    layout->setContentsMargins(1, SectionHeader::height + 1, 1, 1);
    layout->addWidget(content);
    section->setCheckable(true);
    section->setFocusPolicy(Qt::StrongFocus);
    new SectionHeader(section);
    const auto fold = [section, content](bool open) {
        if (!open && content->isAncestorOf(QApplication::focusWidget()))
            section->setFocus();
        content->setVisible(open);
        // Folding is a presentation choice. Keep keyboard commands usable.
        if (!open)
            content->setEnabled(true);
        section->setMaximumHeight(open ? QWIDGETSIZE_MAX : SectionHeader::height + 2);
        section->updateGeometry();
        section->update();
    };
    section->setChecked(settings->value(key, initiallyOpen).toBool());
    fold(section->isChecked());
    QObject::connect(section, &QGroupBox::toggled, settings, [fold, settings, key](bool open) {
        fold(open);
        settings->setValue(key, open);
    });
}

QString NativeUi::editorStyle()
{
    return QStringLiteral(R"(
        QWidget#nativePartEditor { background:#101d2a; }
        QWidget#nativePartEditor QWidget { font-family:"Microsoft YaHei UI","Segoe UI"; font-size:12px; }
        QWidget#nativePartEditor QLabel { color:#abc0d1; }
        QWidget#nativePartEditor QFrame#projectBar { background:#101e2c; border-bottom:1px solid #2c4256; }
        QWidget#nativePartEditor QToolBar#modTools { background:transparent; border:none; padding:0; spacing:3px; }
        QWidget#nativePartEditor QFrame#viewBar { background:#122131; border-bottom:1px solid #2c4256; }
        QWidget#nativePartEditor QFrame#statusBar { background:#122131; border-top:1px solid #2c4256; }
        QWidget#nativePartEditor QFrame#toolRail { background:#101d2a; border-right:1px solid #2c4256; }
        QWidget#nativePartEditor QFrame[separator="true"] { background:#2c4256; border:none; }
        QWidget#nativePartEditor QWidget#partInspector, QWidget#nativePartEditor QWidget#partSidebar,
        QWidget#nativePartEditor QScrollArea { background:#101c29; border:none; }
        QWidget#nativePartEditor QGroupBox { border:none; margin:0; padding:0; color:#edf4fa; }
        QWidget#nativePartEditor QPushButton, QWidget#nativePartEditor QToolButton {
            border:1px solid transparent; padding:4px 6px; border-radius:4px; min-height:19px;
            color:#abc0d1; background:transparent; }
        QWidget#nativePartEditor QGroupBox QPushButton, QWidget#nativePartEditor QToolButton#componentModules,
        QWidget#nativePartEditor QToolButton#componentEdges {
            border:1px solid #315572; background:#1a3449; color:#ceeafa; }
        QWidget#nativePartEditor QToolButton#componentModules, QWidget#nativePartEditor QToolButton#componentEdges {
            padding:3px 4px; font-size:11px; }
        QWidget#nativePartEditor QPushButton:hover, QWidget#nativePartEditor QToolButton:hover {
            background:#233b50; color:#edf4fa; border-color:#385873; }
        QWidget#nativePartEditor QToolButton:checked, QWidget#nativePartEditor QPushButton:checked {
            background:#1a374f; color:#b4e4fb; border-color:#315572; }
        QWidget#nativePartEditor QPushButton#exportPng { background:#87cdec; color:#102332; font-weight:600; padding:6px 11px; }
        QWidget#nativePartEditor QPushButton#exportPng:hover { background:#a6e0f9; }
        QWidget#nativePartEditor QPushButton:disabled, QWidget#nativePartEditor QToolButton:disabled { color:#536c7f; }
        QWidget#nativePartEditor QFrame#toolRail QToolButton { font-size:11px; padding:2px; border-radius:5px; }
        QWidget#nativePartEditor QFrame#toolRail QToolButton:checked { background:#1d4059; border-color:#3b6788; color:#c5efff; }
        QWidget#nativePartEditor QFrame#toolRail QLabel { font:9px "Consolas"; color:#869eaf; }
        QWidget#nativePartEditor QGroupBox#assemblySection QToolButton,
        QWidget#nativePartEditor QGroupBox#layerSection QToolButton,
        QWidget#nativePartEditor QGroupBox#propertiesSection QToolButton { padding:3px 2px; }
        QWidget#nativePartEditor QWidget#assemblyHeaderActions QToolButton,
        QWidget#nativePartEditor QWidget#layerHeaderActions QToolButton { padding:1px; font-size:11px; }
        QWidget#nativePartEditor QToolButton::menu-indicator { image:none; width:0; }
        QWidget#nativePartEditor QListWidget, QWidget#nativePartEditor QTreeWidget {
            background:transparent; color:#abc0d1; border:none; outline:none; font-size:13px; }
        QWidget#nativePartEditor QTreeWidget::item, QWidget#nativePartEditor QListWidget::item {
            min-height:27px; padding:1px 3px; border-radius:4px; border:1px solid transparent; }
        QWidget#nativePartEditor QTreeWidget::item:hover, QWidget#nativePartEditor QListWidget::item:hover { background:#192b3d; }
        QWidget#nativePartEditor QTreeWidget::item:selected, QWidget#nativePartEditor QListWidget::item:selected {
            background:#1c374c; border-color:#315572; color:#e3f4ff; }
        QWidget#nativePartEditor QDoubleSpinBox, QWidget#nativePartEditor QComboBox,
        QWidget#nativePartEditor QLineEdit#projectName, QWidget#nativePartEditor QLineEdit#partName { background:#0e1c2a; color:#edf4fa;
            border:1px solid #2c4256; border-radius:4px; padding:4px 5px; min-height:19px; }
        QWidget#nativePartEditor QDoubleSpinBox, QWidget#nativePartEditor QFrame#viewBar QComboBox,
        QWidget#nativePartEditor QFrame#projectBar QComboBox, QWidget#nativePartEditor QLabel#zoomLevel,
        QWidget#nativePartEditor QLabel#partCoordinates { font:12px "Consolas"; }
        QWidget#nativePartEditor QLineEdit#projectName { background:transparent; border-color:transparent; font-size:13px; }
        QWidget#nativePartEditor QLineEdit#projectName:focus, QWidget#nativePartEditor QLineEdit#partName:focus,
        QWidget#nativePartEditor QDoubleSpinBox:focus,
        QWidget#nativePartEditor QComboBox:focus { border-color:#8bd3f6; background:#0e1c2a; }
        QWidget#nativePartEditor QComboBox { padding-right:8px; }
        QWidget#nativePartEditor QDoubleSpinBox:disabled { color:#71889a; }
        QWidget#nativePartEditor QSplitter::handle { background:#101c29; }
        QWidget#nativePartEditor QFrame#panelGrip { background:#648196; border-radius:1px; }
        QWidget#nativePartEditor QSplitter::handle:hover { background:#3b6788; }
        QWidget#nativePartEditor QFrame#zoomControl { border:1px solid #2c4256; border-radius:4px; background:#0e1c2a; }
        QWidget#nativePartEditor QFrame#zoomControl QToolButton { padding:2px; }
        QWidget#nativePartEditor QScrollBar:vertical { background:transparent; width:7px; margin:0; }
        QWidget#nativePartEditor QScrollBar:horizontal { background:transparent; height:7px; margin:0; }
        QWidget#nativePartEditor QScrollBar::handle { background:#365268; border-radius:3px; min-height:25px; min-width:25px; }
        QWidget#nativePartEditor QScrollBar::handle:hover { background:#638ba8; }
        QWidget#nativePartEditor QScrollBar::add-line, QWidget#nativePartEditor QScrollBar::sub-line {
            width:0; height:0; border:none; }
        QWidget#nativePartEditor QScrollBar::add-page, QWidget#nativePartEditor QScrollBar::sub-page { background:transparent; }
    )");
}
