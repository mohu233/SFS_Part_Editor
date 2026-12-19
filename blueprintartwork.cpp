#include "blueprintartwork.h"
#include "blueprintcatalog.h"

#include <QBuffer>
#include <QCoreApplication>
#include <memory>
#include <utility>
#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLockFile>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <algorithm>
#include <QtEndian>

namespace {
constexpr int MB = 1024 * 1024;
const QString pngPrefix = QStringLiteral("data:image/png;base64,");
const QString cacheName = QStringLiteral("native-previews.json");
const QString customName = QStringLiteral("custom-previews.json");
const QString archiveFormat = QStringLiteral("sfs-blueprint-preview-art");

QByteArray readLimited(const QString &path, int limit)
{
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly) || input.size() > limit)
        return {};
    const auto bytes = input.read(limit + 1);
    return bytes.size() <= limit && input.atEnd() ? bytes : QByteArray();
}

bool writeAtomic(const QString &path, const QByteArray &bytes)
{
    QSaveFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() && f.commit();
}

QJsonObject steam(const QJsonObject &source)
{
    QJsonObject result;
    if (source.value("schema") != 1 || !source.value("parts").isObject())
        return result;
    const auto images = source.value("parts").toObject();
    for (auto it = images.begin(); it != images.end(); ++it) {
        const auto uri = it.value().toString();
        if (!it.key().isEmpty() && uri.startsWith(pngPrefix) && uri.size() > pngPrefix.size())
            result.insert(it.key(), uri.mid(pngPrefix.size()));
    }
    return result;
}

QImage reduced(const QImage &image, int size)
{
    const double scale = qMax(image.width(), image.height()) / double(size);
    if (scale <= 1)
        return image;
    return image.scaled(qMax(1, qRound(image.width() / scale)), qMax(1, qRound(image.height() / scale)),
                        Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

QString seriesKey(const QString &id) { return "part:" + id; }
QString presetKey(const QJsonObject &entry) { return "preset:" + entry.value("key").toString(); }

bool validKey(const QString &key)
{
    return key.size() <= 1024 && !key.contains(QChar::Null)
        && ((key.startsWith("preset:") && key.size()>7) || (key.startsWith("part:") && key.size()>5));
}

// A backup contains already normalized PNGs. Validate the original bytes and
// keep them intact instead of downscaling or re-encoding during migration.
bool validPictures(const QJsonObject &images)
{
    qint64 total = 0;
    for (auto it=images.constBegin(); it!=images.constEnd(); ++it) {
        if (!validKey(it.key()) || !it.value().isString()) return false;
        const auto encoded = it.value().toString().toLatin1();
        const auto decoded = QByteArray::fromBase64Encoding(encoded, QByteArray::AbortOnBase64DecodingErrors);
        if (!decoded || decoded.decoded.size()<33 || decoded.decoded.toBase64()!=encoded) return false;
        const auto &png = decoded.decoded;
        total += png.size();
        if (total>32*MB || !png.startsWith("\x89PNG\r\n\x1a\n") || png.mid(12,4)!="IHDR") return false;
        const auto width = qFromBigEndian<quint32>(png.constData()+16);
        const auto height = qFromBigEndian<quint32>(png.constData()+20);
        if (!width || !height || width>640 || height>640) return false;
        if (BlueprintArtwork::loadImage(png,"png",nullptr).isNull()) return false;
    }
    return true;
}
}

bool BlueprintPicture::hit(QPointF uv) const
{
    if (mask.isNull() || !QRectF(0, 0, 1, 1).contains(uv))
        return false;
    return qAlpha(mask.pixel(qMin(mask.width() - 1, int(uv.x() * mask.width())),
                             qMin(mask.height() - 1, int(uv.y() * mask.height())))) > 24;
}

BlueprintArtwork::BlueprintArtwork(QString directory, quint16 previewPort) : port(previewPort)
{
    // Both desktop versions use the same Steam cache and optional offline library.
    if (directory.isEmpty()) {
        QDir app(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
        directory = app.filePath("BlueprintArtwork");
        if (QCoreApplication::applicationName() == "SFS Texture Editor Native")
            directory = QDir::cleanPath(app.filePath("../SFS Texture Editor/BlueprintArtwork"));
    }
    base = directory;
    const QDir dir(base);
    custom = QJsonDocument::fromJson(readLimited(dir.filePath(customName), 48 * MB)).object();
    const auto previous = QJsonDocument::fromJson(readLimited(dir.filePath(cacheName), 24 * MB)).object();
    if (previous.value("state") == "ready") {
        cached = steam(previous);
        cacheVersion = previous.value("version").toString();
    }
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, this, &BlueprintArtwork::poll);
}

void BlueprintArtwork::setActive(bool enabled)
{
    active = enabled;
    if (active && !pending)
        timer.start(0);
    if (!active)
        timer.stop();
}

void BlueprintArtwork::poll()
{
    if (!active || pending)
        return;
    if (!manager) {
        manager = new QNetworkAccessManager(this);
        manager->setProxy(QNetworkProxy::NoProxy);
    }
    QNetworkRequest req(QUrl(QStringLiteral("http://127.0.0.1:%1/v1/previews").arg(port)));
    req.setTransferTimeout(3500);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    auto *reply = pending = manager->get(req);
    const auto bytes = std::make_shared<QByteArray>();
    connect(reply, &QNetworkReply::readyRead, this, [reply, bytes]{
        if (reply->bytesAvailable() > 24 * MB - bytes->size())
            reply->abort();
        else
            bytes->append(reply->readAll());
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, bytes] {
        pending = nullptr;
        const bool ok = reply->error() == QNetworkReply::NoError
            && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200;
        reply->deleteLater();
        if (!active)
            return;
        acceptPreviews(ok ? *bytes : QByteArray());
        timer.start(state == "collecting" ? 850 : state == "waiting-build" ? 1250 : 4000);
    });
}

bool BlueprintArtwork::acceptPreviews(const QByteArray &bytes)
{
    const auto data = bytes.size() <= 24 * MB ? QJsonDocument::fromJson(bytes).object() : QJsonObject();
    const auto nextState = data.value("state").toString();
    const bool ok = data.value("schema") == 1 && data.value("parts").isObject()
        && (nextState == "ready" || nextState == "waiting-build" || nextState == "collecting");
    const auto next = ok ? steam(data) : QJsonObject();
    const auto nextVersion = ok ? data.value("version").toString() : QString();
    if (checked && live == next && state == (ok ? nextState : QString()) && version == nextVersion)
        return ok;
    checked = true;
    live = next;
    version = nextVersion;
    state = ok ? nextState : QString();
    if (state == "ready" && !version.isEmpty() && !live.isEmpty() && QDir().mkpath(base)) {
        const auto path = QDir(base).filePath(cacheName);
        QLockFile lock(path + ".lock");
        if (lock.tryLock()) {
            const auto old = QJsonDocument::fromJson(readLimited(path, 24 * MB)).object();
            if (old.value("state") == "ready" && old.value("version") == version && steam(old).size() > live.size()) {
                cached = steam(old);
                cacheVersion = version;
            } else if (writeAtomic(path, bytes)) {
                cached = live;
                cacheVersion = version;
            }
        }
    }
    decoded.clear();
    emit changed();
    return ok;
}

void BlueprintArtwork::setOffline(bool enabled)
{
    useOffline = enabled;
    offline = {};
    if (enabled) {
        const auto manifest = QJsonDocument::fromJson(readLimited(QDir(base).filePath("index.json"), 12 * MB)).object();
        if (manifest.value("source") == "https://github.com/Cratior/SFS-parts-and-images") {
            const auto entries = manifest.value("parts").toObject();
            static const QRegularExpression png(R"(\A[^/\\:]+\.png\z)", QRegularExpression::CaseInsensitiveOption);
            for (auto it = entries.begin(); it != entries.end(); ++it)
                if (!it.key().isEmpty() && png.match(it.value().toString()).hasMatch())
                    offline.insert(it.key(), it.value());
        }
    }
    decoded.clear();
    emit changed();
}

QString BlueprintArtwork::status() const
{
    int current = 0, stored = 0, extra = 0;
    const auto &entries = BlueprintCatalog::entries();
    for (const auto &v : entries) {
        const auto item = v.toObject();
        const auto key = item.value("key").toString();
        if (live.contains(key)) ++current;
        else if (cached.contains(key)) ++stored;
        else if (offline.contains(item.value("id").toString())) ++extra;
    }
    QStringList labels;
    if (!state.isEmpty()) labels << tr("Steam %1 实时预览 %2 项").arg(version).arg(current);
    if (stored) labels << tr("Steam %1 本机缓存 %2 项").arg(cacheVersion).arg(stored);
    if (state.isEmpty() && !stored) labels << (checked ? tr("未连接游戏预览") : tr("正在连接游戏预览…"));
    else labels << tr("游戏预览 %1 / %2").arg(current + stored).arg(entries.size());
    if (state == "waiting-build") labels << tr("请在游戏中进入建造界面");
    if (state == "collecting") labels << tr("正在采集");
    if (extra) labels << tr("Cratior 补充 %1 项").arg(extra);
    if (current + stored + extra < entries.size()) labels << tr("缺图项显示轮廓");
    return labels.join(" · ");
}

QImage BlueprintArtwork::loadImage(QByteArray bytes, const QString &suffix, QString *error)
{
    if (error) error->clear();
    auto fail = [error](const QString &message) { if (error) *error = message; return QImage(); };
    if (bytes.isEmpty() || bytes.size() > 12 * MB)
        return fail(tr("图片为空或超过 12 MB。"));
    QBuffer source(&bytes);
    source.open(QIODevice::ReadOnly);
    QImageReader reader(&source);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
    const auto fmt = reader.format().toLower();
    if (fmt != "png" && fmt != "jpeg" && fmt != "webp")
        return fail(tr("请选择有效的 PNG、JPEG 或 WebP 位图。"));
    const auto ext = suffix.toLower();
    if (!ext.isEmpty() && ext != fmt && !(ext == "jpg" && fmt == "jpeg"))
        return fail(tr("图片内容与文件类型不符。"));
    const auto size = reader.size();
    if (size.isEmpty() || size.width() > 8192 || size.height() > 8192 || qint64(size.width()) * size.height() > 25000000)
        return fail(tr("图片边长不能超过 8192 像素，总像素不能超过 2500 万。"));
    const auto image = reader.read();
    if (image.isNull()) return fail(tr("无法解码图片，请确认文件完整。"));
    return reduced(image, 640);
}

bool BlueprintArtwork::changePicture(const QString &key, const QImage &image, QString *error)
{
    auto fail = [error](const QString &message) { if (error) *error = message; return false; };
    if (error) error->clear();
    if (!validKey(key))
        return fail(tr("需要有效的零件或预设标识。"));
    const auto path = QDir(base).filePath(customName);
    QLockFile lock(path + ".lock");
    if (!QDir().mkpath(base) || !lock.tryLock()) return fail(tr("无法访问本机预览图库。"));
    const auto stored = QJsonDocument::fromJson(readLimited(path, 48 * MB));
    if (QFileInfo::exists(path) && !stored.isObject()) return fail(tr("图库损坏，已保留原文件。"));
    auto rows = stored.object();
    rows.remove(key);
    if (!image.isNull()) {
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (!reduced(image, 640).save(&buffer, "PNG")) return fail(tr("无法生成 PNG 预览。"));
        qint64 size = png.size();
        for (const auto &v : std::as_const(rows))
            size += QByteArray::fromBase64(v.toString().toLatin1()).size();
        if (size > 32 * MB) return fail(tr("预览图库超过 32 MB，请先删除不用的预览图片。"));
        rows.insert(key, QString::fromLatin1(png.toBase64()));
    }
    const auto serialized = QJsonDocument(rows).toJson(QJsonDocument::Compact);
    if (serialized.size() > 48 * MB || !writeAtomic(path, serialized))
        return fail(tr("无法保存本机预览图库。"));
    custom = rows;
    decoded.clear();
    emit changed();
    return true;
}

bool BlueprintArtwork::exportLibrary(const QString &destination, QString *error) const
{
    if (error) error->clear();
    auto fail = [error](const QString &text) { if (error) *error = text; return false; };
    const QDir dir(base);
    const auto resolved=[](const QString &path) {
        const QFileInfo info(path);
        const auto canonical=info.canonicalFilePath();
        return canonical.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : canonical;
    };
    for (const auto &name : {customName, cacheName, QStringLiteral("index.json")})
        if (resolved(destination).compare(resolved(dir.filePath(name)),Qt::CaseInsensitive)==0)
            return fail(tr("请选择图库以外的备份文件。"));
    const auto rows=QJsonDocument::fromJson(readLimited(dir.filePath(customName),48*MB));
    if (!rows.isObject() || rows.object().isEmpty())
        return fail(tr("未找到可备份的本机替换图片。"));
    if (!validPictures(rows.object()))
        return fail(tr("本机预览图库存在无效图片，未写入备份。"));
    const QJsonObject archive{{"format",archiveFormat},{"version",1},{"images",rows.object()}};
    const auto bytes=QJsonDocument(archive).toJson(QJsonDocument::Compact);
    if (bytes.size()>48*MB || !writeAtomic(destination,bytes))
        return fail(tr("无法保存图片备份，请检查目录权限和剩余空间。"));
    return true;
}

bool BlueprintArtwork::importLibrary(const QString &source, int *added, int *kept, QString *error)
{
    if (error) error->clear();
    if (added) *added=0;
    if (kept) *kept=0;
    auto fail = [error](const QString &text) { if (error) *error=text; return false; };
    const auto archive=QJsonDocument::fromJson(readLimited(source,48*MB)).object();
    const auto incoming=archive.value("images").toObject();
    if (archive.value("format")!=archiveFormat || archive.value("version")!=1 || incoming.isEmpty())
        return fail(tr("请选择有效的 SFS 零件图片备份（JSON）。"));
    if (!validPictures(incoming))
        return fail(tr("备份包含无效的零件标识、图片或超出容量限制，未导入任何图片。"));
    const auto path=QDir(base).filePath(customName);
    QLockFile lock(path+".lock");
    if (!QDir().mkpath(base) || !lock.tryLock())
        return fail(tr("无法锁定本机预览图库，请稍后重试。"));
    const auto stored=QJsonDocument::fromJson(readLimited(path,48*MB));
    if (QFileInfo::exists(path) && (!stored.isObject() || !validPictures(stored.object())))
        return fail(tr("本机预览图库损坏，已保留原文件。"));
    auto merged=stored.object();
    int count=0;
    for (auto it=incoming.constBegin(); it!=incoming.constEnd(); ++it) {
        if (merged.contains(it.key())) continue;
        merged.insert(it.key(),it.value());
        ++count;
    }
    if (count) {
        const auto bytes=QJsonDocument(merged).toJson(QJsonDocument::Compact);
        if (bytes.size()>48*MB || !validPictures(merged))
            return fail(tr("合并后的图库超过容量限制，未导入任何图片。"));
        if (!writeAtomic(path,bytes))
            return fail(tr("图库保存失败，已保留原文件。"));
    }
    if (added) *added=count;
    if (kept) *kept=incoming.size()-count;
    custom=merged;
    decoded.clear();
    lock.unlock();
    emit changed();
    return true;
}

BlueprintPicture BlueprintArtwork::picture(const QJsonObject &entry, const QString &id, bool seriesOnly) const
{
    const auto preset = presetKey(entry), series = seriesKey(id);
    const auto steamKey = entry.value("customOnly").toBool() || entry.isEmpty() ? id + ":0:0" : entry.value("key").toString();
    const bool specific = !seriesOnly && !entry.value("customOnly").toBool() && custom.contains(preset);
    const auto key = specific ? preset : custom.contains(series) ? series : "default:" + steamKey;
    if (auto *hit = decoded.object(key)) return *hit;
    BlueprintPicture result;
    QString encoded;
    if (specific || custom.contains(series)) {
        result.custom = true;
        result.label = specific ? tr("当前预设替换图片") : tr("系列替换图片");
        encoded = custom.value(key).toString();
    } else if (live.contains(steamKey) || cached.contains(steamKey)) {
        const bool now = live.contains(steamKey);
        result.native = true;
        result.label = now ? tr("Steam %1 实时预览").arg(version) : tr("Steam %1 本机缓存").arg(cacheVersion);
        encoded = (now ? live : cached).value(steamKey).toString();
    } else if (offline.contains(id)) {
        result.label = tr("Cratior 离线图库");
        result.image = loadImage(readLimited(QDir(base).filePath(offline.value(id).toString()), 12 * MB), "png", nullptr);
    } else return {};
    if (!encoded.isEmpty())
        result.image = loadImage(QByteArray::fromBase64(encoded.toLatin1()), "png", nullptr);
    result.mask = reduced(result.image, 80);
    if (result.native && !result.mask.isNull()) {
        QRect pixels;
        for (int y=0; y<result.mask.height(); ++y)
            for (int x=0; x<result.mask.width(); ++x)
                if (qAlpha(result.mask.pixel(x,y)) > 24)
                    pixels |= QRect(x,y,1,1);
        if (!pixels.isEmpty()) {
            const auto factor = QTransform::fromScale(double(result.image.width()) / result.mask.width(),
                                                       double(result.image.height()) / result.mask.height());
            result.image = result.image.copy(factor.mapRect(QRectF(pixels)).toAlignedRect());
            result.mask = result.mask.copy(pixels);
        }
    }
    decoded.insert(key, new BlueprintPicture(result), 1 + (result.image.sizeInBytes()+result.mask.sizeInBytes())/1024);
    return result;
}

void BlueprintArtwork::showDialog(QWidget *parent, const QJsonArray &parts, const QJsonObject &selected)
{
    QDialog window(parent);
    window.setObjectName("blueprintArtDialog");
    window.setWindowTitle(tr("零件图片"));
    window.resize(800, 570);
    auto *layout = new QVBoxLayout(&window);
    auto *body = new QHBoxLayout;
    layout->addLayout(body, 1);
    auto *left = new QVBoxLayout, *right = new QVBoxLayout;
    body->addLayout(left, 1);
    body->addLayout(right, 1);
    auto *search = new QLineEdit;
    search->setObjectName("blueprintArtSearch");
    search->setPlaceholderText(tr("搜索名称、分类或 ID"));
    left->addWidget(search);
    auto *entries = new QListWidget;
    entries->setObjectName("blueprintArtPresets");
    entries->setIconSize({36,36});
    left->addWidget(entries, 1);
    auto *stateText = new QLabel;
    stateText->setWordWrap(true);
    left->addWidget(stateText);
    auto *enable = new QCheckBox(tr("启用 Cratior 离线图库"));
    enable->setObjectName("blueprintArtOffline");
    enable->setToolTip(base);
    enable->setChecked(useOffline);
    left->addWidget(enable);
    auto *scope = new QHBoxLayout;
    auto *one = new QRadioButton(tr("当前预设"));
    auto *all = new QRadioButton(tr("这个零件的所有预设"));
    one->setObjectName("blueprintArtPreset");
    all->setObjectName("blueprintArtSeries");
    one->setChecked(true);
    scope->addWidget(one);
    scope->addWidget(all);
    right->addLayout(scope);
    auto *preview = new QLabel;
    preview->setMinimumSize(190,190);
    preview->setAlignment(Qt::AlignCenter);
    right->addWidget(preview, 1);
    auto *caption = new QLabel;
    caption->setWordWrap(true);
    caption->setTextFormat(Qt::PlainText);
    right->addWidget(caption);
    auto *choose = new QPushButton(tr("选择图片…"));
    choose->setObjectName("blueprintChooseArt");
    right->addWidget(choose);
    auto *hint = new QLabel(tr("使用自制或获授权的 PNG、JPG、WebP，最大 12 MB。图片仅保存在本机编辑器。"));
    hint->setWordWrap(true);
    right->addWidget(hint);
    auto *notice = new QLabel;
    notice->setTextFormat(Qt::PlainText);
    layout->addWidget(notice);
    auto *buttons = new QHBoxLayout;
    layout->addLayout(buttons);
    auto *importButton = new QPushButton(tr("导入图库…"));
    auto *backupButton = new QPushButton(tr("备份图库…"));
    importButton->setObjectName("blueprintImportArtLibrary");
    backupButton->setObjectName("blueprintBackupArtLibrary");
    importButton->setToolTip(tr("导入旧版或 Qt 版生成的 JSON 图片备份，已有图片优先保留。"));
    backupButton->setToolTip(tr("仅备份本机替换图片，不包含游戏缓存或离线图库。"));
    buttons->addWidget(importButton);
    buttons->addWidget(backupButton);
    auto *restore = new QPushButton;
    auto *close = new QPushButton(tr("关闭"));
    auto *apply = new QPushButton(tr("应用图片"));
    restore->setObjectName("blueprintRestoreArt");
    apply->setObjectName("blueprintApplyArt");
    buttons->addWidget(restore);
    buttons->addStretch();
    buttons->addWidget(close);
    buttons->addWidget(apply);
    QImage draft;
    QString draftName;
    QJsonObject current;
    auto preferred = BlueprintCatalog::entryFor(selected).value("key").toString(selected.value("n").toString());
    const auto target = [&] { return all->isChecked() ? seriesKey(current.value("id").toString()) : presetKey(current); };
    const auto refresh = [&] {
        stateText->setText(status());
        const auto &presets = BlueprintCatalog::entries();
        enable->setVisible(presets.isEmpty() || std::any_of(presets.cbegin(), presets.cend(), [this](const auto &value) {
            const auto key = value.toObject().value("key").toString();
            return !live.contains(key) && !cached.contains(key);
        }));
        const auto id = current.value("id").toString();
        const bool valid = !id.isEmpty();
        const auto art = picture(current,id,all->isChecked());
        const auto shown = draft.isNull() ? art.image : draft;
        if (valid && !shown.isNull())
            preview->setPixmap(QPixmap::fromImage(shown.scaled(290,280,Qt::KeepAspectRatio,Qt::SmoothTransformation)));
        else preview->setText(valid ? tr("暂无可预览图片") : tr("没有匹配的零件"));
        auto text = draft.isNull() ? art.label : tr("待应用 · %1").arg(draftName);
        if (draft.isNull() && valid && !art.custom && art.image.isNull())
            text = tr("无预览图片，画布显示轮廓");
        if (draft.isNull() && one->isChecked() && !custom.contains(presetKey(current)) && custom.contains(seriesKey(id)))
            text = tr("沿用系列图片");
        if (all->isChecked() && custom.contains(presetKey(current))) text += tr(" · 当前预设有专用图片，仍会优先显示。");
        caption->setText(text);
        one->setEnabled(valid && !current.value("customOnly").toBool());
        all->setEnabled(valid);
        choose->setEnabled(valid);
        restore->setText(one->isChecked() && custom.contains(seriesKey(id)) ? tr("恢复系列图片") : tr("恢复默认图片"));
        restore->setEnabled(valid && custom.contains(target()));
        apply->setEnabled(valid && !draft.isNull());
    };
    auto catalog = BlueprintCatalog::entries();
    QSet<QString> ids;
    for (const auto &item : std::as_const(catalog)) ids.insert(item.toObject().value("id").toString());
    for (const auto &item : parts) {
        const auto id = item.toObject().value("n").toString();
        if (!ids.contains(id)) {
            catalog.append(QJsonObject{{"id",id},{"key",id},{"label",id},{"customOnly",true},{"categoryLabel",tr("当前蓝图")}});
            ids.insert(id);
        }
    }
    const auto list = [&] {
        const QSignalBlocker block(entries);
        entries->clear();
        int row = 0;
        const auto terms = search->text().simplified().split(' ',Qt::SkipEmptyParts);
        for (const auto &value : std::as_const(catalog)) {
            const auto entry = value.toObject();
            const auto id = entry.value("id").toString(), key = entry.value("key").toString();
            const auto label = entry.value("label").toString(id) + " · " + entry.value("categoryLabel").toString();
            const auto words = label + " " + id + " " + key;
            if (std::any_of(terms.begin(),terms.end(),[&](const QString &t){return !words.contains(t, Qt::CaseInsensitive);}))
                continue;
            if (key == preferred) row = entries->count();
            auto *item = new QListWidgetItem(label,entries);
            item->setData(Qt::UserRole,entry);
            const auto image = picture(entry,id).image;
            if (!image.isNull()) item->setIcon(QPixmap::fromImage(reduced(image,36)));
        }
        entries->setCurrentRow(row);
        current = entries->currentItem() ? entries->currentItem()->data(Qt::UserRole).toJsonObject() : QJsonObject();
        if (current.value("customOnly").toBool()) all->setChecked(true);
        refresh();
    };
    connect(search,&QLineEdit::textChanged,&window,list);
    connect(entries,&QListWidget::currentRowChanged,&window,[&]{
        notice->clear();
        current = entries->currentItem() ? entries->currentItem()->data(Qt::UserRole).toJsonObject() : QJsonObject();
        preferred = current.value("key").toString();
        if (current.value("customOnly").toBool()) all->setChecked(true);
        refresh();
    });
    connect(all,&QRadioButton::toggled,&window,[&] { notice->clear(); refresh(); });
    connect(enable,&QCheckBox::toggled,this,&BlueprintArtwork::setOffline);
    connect(this,&BlueprintArtwork::changed,&window,list);
    connect(close,&QPushButton::clicked,&window,&QDialog::reject);
    connect(importButton,&QPushButton::clicked,&window,[&] {
        const auto path = QFileDialog::getOpenFileName(&window,tr("导入图片备份（保留现有图片）"),{},tr("SFS 零件图片备份 (*.json)"));
        if (path.isEmpty()) return;
        int added=0, kept=0;
        QString error;
        if (importLibrary(path,&added,&kept,&error))
            notice->setText(tr("已导入 %1 张图片，保留 %2 张本机同名图片。").arg(added).arg(kept));
        else
            notice->setText(error);
    });
    connect(backupButton,&QPushButton::clicked,&window,[&] {
        const auto path=QFileDialog::getSaveFileName(&window,tr("备份替换图片"),"sfs-blueprint-art.json",tr("SFS 零件图片备份 (*.json)"));
        if (path.isEmpty()) return;
        QString error;
        notice->setText(exportLibrary(path,&error) ? tr("已备份本机替换图片。") : error);
    });
    connect(choose,&QPushButton::clicked,&window,[&]{
        const auto path = QFileDialog::getOpenFileName(&window,tr("选择图片"),{},tr("图片 (*.png *.jpg *.jpeg *.webp)"));
        if (path.isEmpty()) return;
        QString error;
        draft = loadImage(readLimited(path,12*MB),QFileInfo(path).suffix(),&error);
        draftName = QFileInfo(path).fileName();
        notice->setText(error);
        refresh();
    });
    const auto save = [&](bool clear) {
        QString error;
        if (!changePicture(target(), clear ? QImage() : draft, &error)) { notice->setText(error); return; }
        draft = {};
        notice->setText(clear ? tr("已恢复图片。") : tr("已替换图片。"));
        refresh();
    };
    connect(apply,&QPushButton::clicked,&window,[&]{save(false);});
    connect(restore,&QPushButton::clicked,&window,[&]{save(true);});
    list();
    search->setFocus();
    window.exec();
}
