#include "nativeblueprintdocument.h"

#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QSet>
#include <QStringDecoder>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

constexpr qsizetype maxBlueprintBytes = 24 * 1024 * 1024;
const QByteArray bom("\xef\xbb\xbf", 3);
const QString partsKey = QStringLiteral("parts");
const QString stagesKey = QStringLiteral("stages");
const QString stageIdKey = QStringLiteral("stageId");
const QString partIndexesKey = QStringLiteral("partIndexes");
const QString positionKey = QStringLiteral("p");
const QString orientationKey = QStringLiteral("o");
const QString xKey = QStringLiteral("x");
const QString yKey = QStringLiteral("y");
const QString zKey = QStringLiteral("z");
const QString rotationKey = QStringLiteral("rotation");
const QString scaleXKey = QStringLiteral("scaleX");
const QString scaleYKey = QStringLiteral("scaleY");

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

QByteArray encodeScalar(const QJsonValue &value)
{
    const auto wrapped = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
    return wrapped.mid(1, wrapped.size() - 2);
}

// Keep object member order and original number tokens alongside the Qt values.
// Stage and part edits then retain each value's source numbers as indices change.
struct JsonNode
{
    QJsonValue scalar;
    QByteArray number;
    QStringList keys;
    QList<JsonNode> children;

    JsonNode() = default;
    explicit JsonNode(QJsonValue value) : scalar(std::move(value)) {}

    static JsonNode object() { return JsonNode(QJsonObject{}); }
    static JsonNode array() { return JsonNode(QJsonArray{}); }

    const JsonNode *get(const QString &key) const
    {
        const qsizetype index = keys.indexOf(key);
        return index < 0 ? nullptr : &children.at(index);
    }

    JsonNode *get(const QString &key)
    {
        const qsizetype index = keys.indexOf(key);
        return index < 0 ? nullptr : &children[index];
    }

    QJsonValue getScalar(const QString &key) const
    {
        const JsonNode *node = get(key);
        return node ? node->scalar : QJsonValue(QJsonValue::Undefined);
    }

    JsonNode &put(const QString &key, JsonNode value)
    {
        if (JsonNode *current = get(key)) {
            *current = std::move(value);
            return *current;
        }
        keys.append(key);
        children.append(std::move(value));
        return children.last();
    }

    QJsonValue json() const
    {
        if (scalar.isObject()) {
            QJsonObject result;
            for (qsizetype index = 0; index < keys.size(); ++index)
                result.insert(keys.at(index), children.at(index).json());
            return result;
        }
        if (scalar.isArray()) {
            QJsonArray result;
            for (const JsonNode &node : children)
                result.append(node.json());
            return result;
        }
        return scalar;
    }

    bool operator==(const JsonNode &other) const
    {
        if (scalar != other.scalar)
            return false;
        if (number != other.number) {
            const QByteArray left = number.isEmpty() ? encodeScalar(scalar) : number;
            const QByteArray right = other.number.isEmpty() ? encodeScalar(other.scalar) : other.number;
            if (left != right)
                return false;
        }
        return keys == other.keys && children == other.children;
    }
};

// QJsonDocument validates the complete grammar and bounds nesting before this
// reader runs. This second pass retains tokens Qt's object representation drops.
class JsonSourceReader
{
public:
    explicit JsonSourceReader(QByteArrayView source) : m_source(source) {}

    JsonNode read()
    {
        skipSpace();
        switch (m_source[m_offset]) {
        case '{': return readContainer(true);
        case '[': return readContainer(false);
        case '"': return JsonNode(readString());
        case 't': m_offset += 4; return JsonNode(true);
        case 'f': m_offset += 5; return JsonNode(false);
        case 'n': m_offset += 4; return JsonNode(QJsonValue(QJsonValue::Null));
        default: return readNumber();
        }
    }

private:
    void skipSpace()
    {
        while (m_offset < m_source.size()) {
            const char next = m_source[m_offset];
            if (next != ' ' && next != '\r' && next != '\n' && next != '\t')
                return;
            ++m_offset;
        }
    }

    QString readString()
    {
        const qsizetype start = m_offset++;
        while (m_source[m_offset] != '"') {
            if (m_source[m_offset] == '\\')
                ++m_offset;
            ++m_offset;
        }
        ++m_offset;
        QByteArray wrapped("[");
        wrapped.append(m_source.data() + start, m_offset - start);
        wrapped.append(']');
        return QJsonDocument::fromJson(wrapped).array().first().toString();
    }

    JsonNode readNumber()
    {
        const qsizetype start = m_offset;
        while (m_offset < m_source.size()) {
            const char next = m_source[m_offset];
            if ((next < '0' || next > '9') && next != '-' && next != '+' && next != '.'
                && next != 'e' && next != 'E')
                break;
            ++m_offset;
        }
        const QByteArray raw(m_source.data() + start, m_offset - start);
        bool integer = false;
        const qint64 whole = raw.toLongLong(&integer);
        JsonNode result(integer ? QJsonValue(whole) : QJsonValue(raw.toDouble()));
        result.number = raw;
        return result;
    }

    JsonNode readContainer(bool object)
    {
        JsonNode result = object ? JsonNode::object() : JsonNode::array();
        QHash<QString, qsizetype> positions;
        const char end = object ? '}' : ']';
        ++m_offset;
        skipSpace();
        while (m_source[m_offset] != end) {
            if (object) {
                QString key = readString();
                skipSpace();
                ++m_offset; // separator between key and value
                JsonNode member = read();
                const auto position = positions.constFind(key);
                if (position != positions.cend()) {
                    result.children[*position] = std::move(member);
                } else {
                    positions.insert(key, result.children.size());
                    result.keys.append(std::move(key));
                    result.children.append(std::move(member));
                }
            } else {
                result.children.append(read());
            }
            skipSpace();
            if (m_source[m_offset] == end)
                break;
            ++m_offset; // separator between entries
            skipSpace();
        }
        ++m_offset;
        return result;
    }

    QByteArrayView m_source;
    qsizetype m_offset = 0;
};

bool parseObject(const QByteArray &bytes, JsonNode *out, bool *withBom, QString *error)
{
    if (error)
        error->clear();
    if (bytes.size() > maxBlueprintBytes)
        return fail(error, QStringLiteral("蓝图大小超过 24 MB。"));
    const bool hasBom = bytes.startsWith(bom);
    const QByteArray source = hasBom ? bytes.mid(bom.size()) : bytes;
    QStringDecoder utf8(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    const QString decoded = utf8(source);
    if (utf8.hasError())
        return fail(error, QStringLiteral("蓝图不是有效的 UTF-8 文件。"));

    QJsonParseError problem;
    const QJsonDocument validated = QJsonDocument::fromJson(source, &problem);
    if (problem.error != QJsonParseError::NoError)
        return fail(error, QStringLiteral("JSON 格式无效：%1").arg(problem.errorString()));
    if (!validated.isObject())
        return fail(error, QStringLiteral("蓝图或零件 JSON 必须是对象。"));

    *out = JsonSourceReader(source).read();
    if (withBom)
        *withBom = hasBom;
    return true;
}

void writeNode(QByteArray &output, const JsonNode &node, bool pretty, int depth)
{
    const bool object = node.scalar.isObject();
    if (!object && !node.scalar.isArray()) {
        output.append(node.number.isEmpty() ? encodeScalar(node.scalar) : node.number);
        return;
    }
    output.append(object ? '{' : '[');
    for (qsizetype index = 0; index < node.children.size(); ++index) {
        if (index)
            output.append(',');
        if (pretty) {
            output.append('\n');
            output.append(QByteArray(depth * 2 + 2, ' '));
        }
        if (object) {
            output.append(encodeScalar(node.keys.at(index)));
            output.append(pretty ? ": " : ":");
        }
        writeNode(output, node.children.at(index), pretty, depth + 1);
    }
    if (pretty && !node.children.isEmpty()) {
        output.append('\n');
        output.append(QByteArray(depth * 2, ' '));
    }
    output.append(object ? '}' : ']');
}

bool finite(const QJsonValue &value)
{
    return value.isDouble() && std::isfinite(value.toDouble());
}

bool validatePart(const JsonNode &part, const QString &name, QString *error)
{
    const QJsonValue id = part.getScalar(QStringLiteral("n"));
    if (!part.scalar.isObject() || id.toString().trimmed().isEmpty())
        return fail(error, QStringLiteral("%1缺少有效零件名 n").arg(name));
    const JsonNode *position = part.get(positionKey);
    if (!position || !position->scalar.isObject())
        return fail(error, QStringLiteral("%1缺少坐标 p").arg(name));
    if (!finite(position->getScalar(xKey)) || !finite(position->getScalar(yKey)))
        return fail(error, QStringLiteral("%1的位置必须是有限数字。").arg(name));

    const JsonNode *orientation = part.get(orientationKey);
    if (orientation && !orientation->scalar.isNull()) {
        if (!orientation->scalar.isObject())
            return fail(error, QStringLiteral("%1的方向 o 必须是对象。").arg(name));
        for (const QString &key : {xKey, yKey, zKey}) {
            if (const auto *value = orientation->get(key); value && !finite(value->scalar))
                return fail(error, QStringLiteral("%1方向 o.%2 必须是有限数字。").arg(name, key));
        }
    }
    return true;
}

const JsonNode *at(const JsonNode *array, int index)
{
    return array && array->scalar.isArray() && index >= 0 && index < array->children.size()
        ? &array->children.at(index) : nullptr;
}

QList<int> orderedIndexes(const JsonNode &parts, const QList<int> &indices)
{
    QSet<int> unique;
    for (int index : indices) {
        if (index < 0 || index >= parts.children.size())
            return {};
        unique.insert(index);
    }
    QList<int> sorted = unique.values();
    std::sort(sorted.begin(), sorted.end());
    return sorted;
}

QJsonObject transformOf(double x, double y, double rotation, double scaleX, double scaleY)
{
    return {{xKey, x}, {yKey, y}, {rotationKey, rotation}, {scaleXKey, scaleX}, {scaleYKey, scaleY}};
}

QJsonObject nodeTransform(const JsonNode &part)
{
    const JsonNode *position = part.get(positionKey);
    const JsonNode *orientation = part.get(orientationKey);
    return transformOf(position->getScalar(xKey).toDouble(), position->getScalar(yKey).toDouble(),
                       orientation ? orientation->getScalar(zKey).toDouble(0) : 0,
                       orientation ? orientation->getScalar(xKey).toDouble(1) : 1,
                       orientation ? orientation->getScalar(yKey).toDouble(1) : 1);
}

void applyTransform(JsonNode &part, const QJsonObject &previous, const QJsonObject &next)
{
    JsonNode &position = *part.get(positionKey);
    for (const QString &key : {xKey, yKey}) {
        if (next.value(key).toDouble() != previous.value(key).toDouble())
            position.put(key, JsonNode(next.value(key)));
    }

    if (next.value(scaleXKey).toDouble() == previous.value(scaleXKey).toDouble()
        && next.value(scaleYKey).toDouble() == previous.value(scaleYKey).toDouble()
        && next.value(rotationKey).toDouble() == previous.value(rotationKey).toDouble())
        return;

    JsonNode *orientation = part.get(orientationKey);
    if (!orientation || orientation->scalar.isNull())
        orientation = &part.put(orientationKey, JsonNode::object());
    const auto set = [&next, &previous, orientation](const QString &target, const QString &key) {
        if (!orientation->get(target) || next.value(key).toDouble() != previous.value(key).toDouble())
            orientation->put(target, JsonNode(next.value(key)));
    };
    set(xKey, scaleXKey);
    set(yKey, scaleYKey);
    set(zKey, rotationKey);
}

const JsonNode *catalogDefaults(const QJsonObject &entry)
{
    static const auto order = [] {
        QHash<QString, JsonNode> originals;
        QFile file(QStringLiteral(":/sfs-editor/blueprint-parts.json"));
        if (!file.open(QIODevice::ReadOnly))
            return originals;
        const QByteArray source = file.readAll();
        if (!QJsonDocument::fromJson(source).isArray())
            return originals;
        const JsonNode catalog = JsonSourceReader(source).read();
        for (const auto &preset : catalog.children) {
            if (const auto *defaults = preset.get(QStringLiteral("defaults")))
                originals.insert(preset.getScalar(QStringLiteral("key")).toString(), *defaults);
        }
        return originals;
    }();
    const auto match = order.constFind(entry.value(QStringLiteral("key")).toString());
    return match == order.constEnd() ? nullptr : &match.value();
}

JsonNode catalogValue(const QJsonValue &value, const JsonNode *authored = nullptr)
{
    if (value.isObject()) {
        const auto object = value.toObject();
        JsonNode result = JsonNode::object();
        if (authored && authored->scalar.isObject()) {
            for (const auto &key : authored->keys) {
                if (object.contains(key))
                    result.put(key, catalogValue(object.value(key), authored->get(key)));
            }
        }
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            if (!result.get(it.key()))
                result.put(it.key(), catalogValue(it.value()));
        }
        return result;
    }
    if (value.isArray()) {
        JsonNode result = JsonNode::array();
        const auto entries = value.toArray();
        for (qsizetype i = 0; i < entries.size(); ++i) {
            const auto *original = authored && authored->scalar.isArray() && i < authored->children.size()
                ? &authored->children.at(i) : nullptr;
            result.children.append(catalogValue(entries.at(i), original));
        }
        return result;
    }
    return JsonNode(value);
}

JsonNode authoredCatalogPart(const QJsonObject &part, const QJsonObject &entry)
{
    JsonNode result = JsonNode::object();
    // Catalog values start with the standard save fields, then retain the catalog's
    // parameter order. Unlike legacy blueprint literals, catalog numbers are new values.
    const QStringList core{QStringLiteral("n"), positionKey, orientationKey, QStringLiteral("t")};
    for (const auto &key : core)
        result.put(key, catalogValue(part.value(key)));
    if (const auto *defaults = catalogDefaults(entry)) {
        for (const auto &key : defaults->keys) {
            if (!result.get(key) && part.contains(key))
                result.put(key, catalogValue(part.value(key), defaults->get(key)));
        }
    }
    for (auto it = part.constBegin(); it != part.constEnd(); ++it) {
        if (!result.get(it.key()))
            result.put(it.key(), catalogValue(it.value()));
    }
    return result;
}

bool movePartBy(JsonNode &part, const QPointF &offset, QString *error)
{
    const auto before = nodeTransform(part);
    const double x = before.value(xKey).toDouble() + offset.x();
    const double y = before.value(yKey).toDouble() + offset.y();
    if (!std::isfinite(x) || !std::isfinite(y))
        return fail(error, QStringLiteral("零件位置超出范围。"));
    auto after = before;
    after.insert(xKey, x);
    after.insert(yKey, y);
    applyTransform(part, before, after);
    return true;
}

bool canAppend(const JsonNode &root, qsizetype count, QString *error)
{
    const qsizetype oldCount = root.get(partsKey)->children.size();
    if (count > std::numeric_limits<int>::max() - oldCount)
        return fail(error, QStringLiteral("零件数量超出范围。"));
    const qsizetype newCount = oldCount + count;
    const JsonNode *stages = root.get(stagesKey);
    if (!stages)
        return true;
    for (const auto &stage : stages->children) {
        const JsonNode *indices = stage.get(partIndexesKey);
        if (!indices || !indices->scalar.isArray())
            continue;
        for (const auto &member : indices->children) {
            const double index = member.scalar.toDouble(-1);
            if (index >= oldCount && index < newCount && std::trunc(index) == index)
                return fail(error, QStringLiteral("分级引用了缺失的零件，新增会将该分级误绑定到新零件"));
        }
    }
    return true;
}

void appendNodes(JsonNode &root, QList<JsonNode> nodes, QList<int> *added)
{
    auto &parts = root.get(partsKey)->children;
    if (added) {
        added->reserve(nodes.size());
        for (qsizetype i = 0; i < nodes.size(); ++i)
            added->append(static_cast<int>(parts.size() + i));
    }
    parts.append(std::move(nodes));
}

void remapStagesAfterRemoval(JsonNode &root, const QList<int> &newIndices)
{
    JsonNode *stages = root.get(stagesKey);
    if (!stages)
        return;
    for (auto &stage : stages->children) {
        JsonNode *indices = stage.get(partIndexesKey);
        if (!indices || !indices->scalar.isArray())
            continue;
        QList<JsonNode> next;
        next.reserve(indices->children.size());
        bool changed = false;
        for (const auto &member : std::as_const(indices->children)) {
            const double index = member.scalar.toDouble(-1);
            if (index < 0 || index >= newIndices.size() || !std::isfinite(index) || std::trunc(index) != index) {
                next.append(member);
                continue;
            }
            const int replacement = newIndices.at(static_cast<qsizetype>(index));
            changed |= replacement != index;
            if (replacement == index)
                next.append(member);
            else if (replacement >= 0)
                next.append(JsonNode(replacement));
        }
        if (changed)
            indices->children = std::move(next);
    }
}

void numberStages(JsonNode &stages)
{
    for (qsizetype index = 0; index < stages.children.size(); ++index) {
        JsonNode &stage = stages.children[index];
        const QJsonValue stageId = stage.getScalar(stageIdKey);
        if (stage.scalar.isObject() && (!stageId.isDouble() || stageId.toDouble() != index + 1))
            stage.put(stageIdKey, JsonNode(QJsonValue(qint64(index + 1))));
    }
}

const JsonNode *editableStage(const JsonNode &root, int index, QString *error)
{
    const JsonNode *stage = at(root.get(stagesKey), index);
    if (!stage) {
        fail(error, QStringLiteral("分级索引超出蓝图范围。"));
        return nullptr;
    }
    const QJsonValue list = stage->getScalar(partIndexesKey);
    if (!stage->scalar.isObject() || (!list.isUndefined() && !list.isNull() && !list.isArray())) {
        fail(error, QStringLiteral("分级的零件列表格式无效。"));
        return nullptr;
    }
    return stage;
}

} // namespace

struct NativeBlueprintDocument::Storage
{
    JsonNode root;
    bool hasBom = false;
};

NativeBlueprintDocument::NativeBlueprintDocument() : m_storage(std::make_shared<Storage>())
{
    JsonNode &root = m_storage->root;
    root = JsonNode::object();
    root.put(QStringLiteral("center"), JsonNode(10));
    root.put(partsKey, JsonNode::array());
    root.put(stagesKey, JsonNode::array());
    root.put(rotationKey, JsonNode(0));
    JsonNode &offset = root.put(QStringLiteral("offset"), JsonNode::object());
    offset.put(xKey, JsonNode(0));
    offset.put(yKey, JsonNode(0));
    root.put(QStringLiteral("interiorView"), JsonNode(false));
}

NativeBlueprintDocument::Storage &NativeBlueprintDocument::edit()
{
    if (!m_storage.unique())
        m_storage = std::make_shared<Storage>(*m_storage);
    return *m_storage;
}

bool NativeBlueprintDocument::parse(const QByteArray &bytes, NativeBlueprintDocument *out, QString *error)
{
    if (!out)
        return fail(error, QStringLiteral("无法载入蓝图。"));
    auto next = std::make_shared<Storage>();
    if (!parseObject(bytes, &next->root, &next->hasBom, error))
        return false;
    const JsonNode *parts = next->root.get(partsKey);
    if (!parts || !parts->scalar.isArray())
        return fail(error, QStringLiteral("需要 SFS Blueprint.txt，文件必须包含 parts 零件列表"));
    const QJsonValue stages = next->root.getScalar(stagesKey);
    if (!stages.isUndefined() && !stages.isNull() && !stages.isArray())
        return fail(error, QStringLiteral("stages 分级必须是列表。"));
    for (qsizetype index = 0; index < parts->children.size(); ++index) {
        if (!validatePart(parts->children.at(index), QStringLiteral("零件 %1").arg(index + 1), error))
            return false;
    }
    out->m_storage = std::move(next);
    return true;
}

bool NativeBlueprintDocument::hasBom() const
{
    return m_storage->hasBom;
}

QJsonObject NativeBlueprintDocument::data() const
{
    return m_storage->root.json().toObject();
}

qsizetype NativeBlueprintDocument::partCount() const
{
    return m_storage->root.get(partsKey)->children.size();
}

QJsonArray NativeBlueprintDocument::parts() const
{
    const JsonNode &root = m_storage->root;
    return root.get(partsKey)->json().toArray();
}

QJsonArray NativeBlueprintDocument::stages() const
{
    const JsonNode &root = m_storage->root;
    const JsonNode *stages = root.get(stagesKey);
    return stages ? stages->json().toArray() : QJsonArray{};
}

QJsonObject NativeBlueprintDocument::part(int index) const
{
    const JsonNode &root = m_storage->root;
    const JsonNode *part = at(root.get(partsKey), index);
    return part ? part->json().toObject() : QJsonObject{};
}

QByteArray NativeBlueprintDocument::serialize(bool pretty, bool preserveBom) const
{
    QByteArray result;
    if (preserveBom && hasBom())
        result.append(bom);
    writeNode(result, m_storage->root, pretty, 0);
    result.append('\n');
    return result;
}

QByteArray NativeBlueprintDocument::serializePart(int index, bool pretty) const
{
    const JsonNode &root = m_storage->root;
    const JsonNode *part = at(root.get(partsKey), index);
    QByteArray result;
    if (part)
        writeNode(result, *part, pretty, 0);
    return result;
}

QJsonObject NativeBlueprintDocument::catalogPart(const QJsonObject &entry, QString *error)
{
    if (error)
        error->clear();
    const auto id = entry.value(QStringLiteral("id")).toString();
    if (id.trimmed().isEmpty()) {
        fail(error, QStringLiteral("需要带有效 id 的游戏目录零件"));
        return {};
    }

    QJsonObject part{{QStringLiteral("n"), id}, {QStringLiteral("t"), QStringLiteral("-Infinity")}};
    const auto defaults = entry.value(QStringLiteral("defaults")).toObject();
    for (auto it = defaults.constBegin(); it != defaults.constEnd(); ++it)
        part.insert(it.key(), it.value());

    const auto complete = [&part](const QString &key, QJsonObject base) {
        const QJsonObject preset = part.value(key).toObject();
        for (auto it = preset.constBegin(); it != preset.constEnd(); ++it)
            base.insert(it.key(), it.value());
        part.insert(key, base);
    };
    complete(positionKey, {{xKey, 0}, {yKey, 0}});
    complete(orientationKey, {{xKey, 1}, {yKey, 1}, {zKey, 0}});
    return validatePart(authoredCatalogPart(part, entry), QStringLiteral("零件"), error) ? part : QJsonObject{};
}

bool NativeBlueprintDocument::addCatalogPart(const QJsonObject &entry, const QPointF &position, int *added,
                                             QString *error)
{
    if (added)
        *added = -1;
    const QJsonObject definition = catalogPart(entry, error);
    if (definition.isEmpty())
        return false;
    if (!std::isfinite(position.x()) || !std::isfinite(position.y()))
        return fail(error, QStringLiteral("零件位置超出范围。"));
    if (!canAppend(m_storage->root, 1, error))
        return false;
    JsonNode part = authoredCatalogPart(definition, entry);
    const auto before = nodeTransform(part);
    auto after = before;
    after.insert(xKey, position.x());
    after.insert(yKey, position.y());
    applyTransform(part, before, after);
    if (added)
        *added = static_cast<int>(partCount());
    appendNodes(edit().root, {std::move(part)}, nullptr);
    return true;
}

bool NativeBlueprintDocument::appendSerializedParts(const QList<QByteArray> &parts, const QPointF &offset,
                                                     QList<int> *added, QString *error)
{
    if (added)
        added->clear();
    if (error)
        error->clear();
    if (!std::isfinite(offset.x()) || !std::isfinite(offset.y()))
        return fail(error, QStringLiteral("零件偏移必须为有限数字。"));
    if (parts.isEmpty())
        return true;
    if (!canAppend(m_storage->root, parts.size(), error))
        return false;

    QList<JsonNode> copies;
    copies.reserve(parts.size());
    for (const auto &entry : parts) {
        JsonNode part;
        if (!parseObject(entry, &part, nullptr, error) || !validatePart(part, QStringLiteral("零件"), error)
            || !movePartBy(part, offset, error))
            return false;
        copies.append(std::move(part));
    }
    appendNodes(edit().root, std::move(copies), added);
    return true;
}

bool NativeBlueprintDocument::duplicateParts(const QList<int> &indices, QList<int> *added, QString *error)
{
    if (added)
        added->clear();
    if (error)
        error->clear();
    const JsonNode &root = m_storage->root;
    const JsonNode &parts = *root.get(partsKey);
    const QList<int> ordered = orderedIndexes(parts, indices);
    if (ordered.isEmpty())
        return indices.isEmpty() || fail(error, QStringLiteral("零件索引超出蓝图范围。"));
    if (!canAppend(root, ordered.size(), error))
        return false;

    QList<JsonNode> copies;
    copies.reserve(ordered.size());
    for (int index : ordered) {
        JsonNode part = parts.children.at(index);
        if (!movePartBy(part, QPointF(0.25, 0.25), error))
            return false;
        copies.append(std::move(part));
    }
    appendNodes(edit().root, std::move(copies), added);
    return true;
}

bool NativeBlueprintDocument::removeParts(const QList<int> &indices, QList<int> *oldToNew, QString *error)
{
    if (oldToNew)
        oldToNew->clear();
    if (error)
        error->clear();
    const JsonNode &parts = *m_storage->root.get(partsKey);
    const QList<int> ordered = orderedIndexes(parts, indices);
    if (ordered.isEmpty())
        return indices.isEmpty() || fail(error, QStringLiteral("零件索引超出蓝图范围。"));

    QList<JsonNode> retained;
    retained.reserve(parts.children.size() - ordered.size());
    QList<int> mapped(parts.children.size(), -1);
    qsizetype removed = 0;
    for (qsizetype index = 0; index < parts.children.size(); ++index) {
        if (removed < ordered.size() && index == ordered.at(removed)) {
            ++removed;
        } else {
            mapped[index] = static_cast<int>(retained.size());
            retained.append(parts.children.at(index));
        }
    }
    JsonNode &root = edit().root;
    remapStagesAfterRemoval(root, mapped);
    root.get(partsKey)->children = std::move(retained);
    if (oldToNew)
        *oldToNew = std::move(mapped);
    return true;
}

bool NativeBlueprintDocument::mirrorParts(const QList<int> &indices, double axis, bool duplicate,
                                          QList<int> *selection, QString *error)
{
    if (selection)
        selection->clear();
    if (error)
        error->clear();
    if (!std::isfinite(axis))
        return fail(error, QStringLiteral("镜像轴必须为有限数字。"));
    const JsonNode &root = m_storage->root;
    const JsonNode &parts = *root.get(partsKey);
    const QList<int> ordered = orderedIndexes(parts, indices);
    if (ordered.isEmpty())
        return indices.isEmpty() || fail(error, QStringLiteral("零件索引超出蓝图范围。"));
    if (duplicate && !canAppend(root, ordered.size(), error))
        return false;

    QList<JsonNode> mirrored;
    mirrored.reserve(ordered.size());
    for (int index : ordered) {
        JsonNode part = parts.children.at(index);
        const auto before = nodeTransform(part);
        const double x = axis + (axis - before.value(xKey).toDouble());
        if (!std::isfinite(x))
            return fail(error, QStringLiteral("零件位置超出范围。"));
        auto after = before;
        after.insert(xKey, x);
        after.insert(rotationKey, -before.value(rotationKey).toDouble());
        after.insert(scaleXKey, -before.value(scaleXKey).toDouble());
        applyTransform(part, before, after);
        mirrored.append(std::move(part));
    }
    if (duplicate) {
        appendNodes(edit().root, std::move(mirrored), selection);
    } else {
        auto &edited = edit().root.get(partsKey)->children;
        for (qsizetype i = 0; i < ordered.size(); ++i)
            edited[ordered.at(i)] = std::move(mirrored[i]);
        if (selection)
            *selection = ordered;
    }
    return true;
}

QJsonObject NativeBlueprintDocument::partTransform(const QJsonObject &part)
{
    const QJsonObject p = part.value(positionKey).toObject();
    const QJsonObject o = part.value(orientationKey).toObject();
    return transformOf(p.value(xKey).toDouble(), p.value(yKey).toDouble(), o.value(zKey).toDouble(),
                       o.value(xKey).toDouble(1), o.value(yKey).toDouble(1));
}

bool NativeBlueprintDocument::setPartTransform(int index, const QJsonObject &changes, QString *error)
{
    if (error)
        error->clear();
    const JsonNode &root = m_storage->root;
    const JsonNode *part = at(root.get(partsKey), index);
    if (!part)
        return fail(error, QStringLiteral("零件索引超出蓝图范围。"));
    const QJsonObject previous = nodeTransform(*part);
    QJsonObject next = previous;
    for (auto it = previous.constBegin(); it != previous.constEnd(); ++it) {
        const QJsonValue requested = changes.value(it.key());
        if (requested.isUndefined())
            continue;
        if (!finite(requested))
            return fail(error, QStringLiteral("请输入有效数字。"));
        if (requested.toDouble() != it.value().toDouble())
            next.insert(it.key(), requested);
    }
    for (const QString &key : {scaleXKey, scaleYKey}) {
        if (next.value(key).toDouble() == 0 && previous.value(key).toDouble() != 0)
            return fail(error, QStringLiteral("拉伸倍率不能为 0。"));
    }
    if (next != previous)
        applyTransform(edit().root.get(partsKey)->children[index], previous, next);
    return true;
}

bool NativeBlueprintDocument::translateParts(const QList<int> &indices, const QPointF &delta, QString *error)
{
    if (error)
        error->clear();
    if (!std::isfinite(delta.x()) || !std::isfinite(delta.y()))
        return fail(error, QStringLiteral("零件偏移必须为有限数字。"));
    const JsonNode &root = m_storage->root;
    const JsonNode &parts = *root.get(partsKey);
    const QList<int> ordered = orderedIndexes(parts, indices);
    if (ordered.isEmpty())
        return indices.isEmpty() || fail(error, QStringLiteral("零件索引超出蓝图范围。"));
    if (delta.isNull())
        return true;

    QList<QPointF> positions;
    positions.reserve(ordered.size());
    for (int index : ordered) {
        const JsonNode &part = parts.children.at(index);
        const JsonNode &p = *part.get(positionKey);
        const QPointF position(p.getScalar(xKey).toDouble(), p.getScalar(yKey).toDouble());
        const QPointF next = position + delta;
        if (!std::isfinite(next.x()) || !std::isfinite(next.y()))
            return fail(error, QStringLiteral("零件位置超出范围。"));
        positions.append(next);
    }

    auto &edited = edit().root.get(partsKey)->children;
    for (qsizetype step = 0; step < ordered.size(); ++step) {
        JsonNode &p = *edited[ordered.at(step)].get(positionKey);
        const QPointF next = positions.at(step);
        if (next.x() != p.getScalar(xKey).toDouble())
            p.put(xKey, JsonNode(next.x()));
        if (next.y() != p.getScalar(yKey).toDouble())
            p.put(yKey, JsonNode(next.y()));
    }
    return true;
}

bool NativeBlueprintDocument::setPartParameter(int index, const QString &group, const QString &key,
                                                const QJsonValue &value, QString *error)
{
    if (error)
        error->clear();
    const JsonNode &root = m_storage->root;
    const JsonNode *part = at(root.get(partsKey), index);
    if (!part)
        return fail(error, QStringLiteral("零件索引超出蓝图范围。"));
    const JsonNode *parameters = part->get(group);
    const QJsonValue original = parameters ? parameters->getScalar(key) : QJsonValue(QJsonValue::Undefined);
    if (group == positionKey || group == orientationKey || original.type() != value.type()
        || (!value.isBool() && !value.isString() && !finite(value)))
        return fail(error, QStringLiteral("请使用该零件参数的原有类型。"));
    if (original == value || (original.isDouble() && original.toDouble() == value.toDouble()))
        return true;
    edit().root.get(partsKey)->children[index].get(group)->put(key, JsonNode(value));
    return true;
}

bool NativeBlueprintDocument::setSkin(int index, const QJsonObject &values, QString *error)
{
    if (error)
        error->clear();
    const JsonNode &root = m_storage->root;
    const JsonNode *part = at(root.get(partsKey), index);
    if (!part)
        return fail(error, QStringLiteral("零件索引超出蓝图范围。"));
    const auto current = part->getScalar("T");
    if (!current.isUndefined() && !current.isNull() && !current.isObject())
        return fail(error, QStringLiteral("零件的 T 字段格式不正确。"));
    for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
        if ((it.key() != "color_tex" && it.key() != "shape_tex" && it.key() != "shade_tex")
            || !it.value().isString())
            return fail(error, QStringLiteral("贴图字段无效。"));
    }
    if (values.isEmpty())
        return true;
    auto &target = edit().root.get(partsKey)->children[index];
    auto &textures = current.isObject() ? *target.get("T") : target.put("T", JsonNode::object());
    for (auto it = values.constBegin(); it != values.constEnd(); ++it)
        textures.put(it.key(), JsonNode(it.value()));
    return true;
}

bool NativeBlueprintDocument::replacePart(int index, const QByteArray &bytes, QString *error)
{
    if (error)
        error->clear();
    const JsonNode &root = m_storage->root;
    const JsonNode *part = at(root.get(partsKey), index);
    if (!part)
        return fail(error, QStringLiteral("零件索引超出蓝图范围。"));
    JsonNode updated;
    if (!parseObject(bytes, &updated, nullptr, error) || !validatePart(updated, QStringLiteral("零件"), error))
        return false;
    if (!(updated == *part))
        edit().root.get(partsKey)->children[index] = std::move(updated);
    return true;
}

bool NativeBlueprintDocument::setInteriorView(bool enabled)
{
    const QString key = QStringLiteral("interiorView");
    if (m_storage->root.getScalar(key) != QJsonValue(enabled))
        edit().root.put(key, JsonNode(enabled));
    return true;
}

bool NativeBlueprintDocument::setInterstageGeometry(int index, double height, double widthBottom)
{
    if (!std::isfinite(height) || !std::isfinite(widthBottom))
        return false;
    const JsonNode &root = m_storage->root;
    const JsonNode *part = at(root.get(partsKey), index);
    if (!part)
        return false;

    const QString group = QStringLiteral("N");
    const QString heightKey = QStringLiteral("height");
    const QString widthKey = QStringLiteral("width_b");
    const JsonNode *original = part->get(group);
    const auto same = [original](const QString &name, double wanted) {
        const QJsonValue current = original ? original->getScalar(name) : QJsonValue(QJsonValue::Undefined);
        return current.isDouble() && current.toDouble() == wanted;
    };
    const bool changeHeight = !same(heightKey, height);
    const bool changeWidth = !same(widthKey, widthBottom);
    if (!changeHeight && !changeWidth)
        return true;

    JsonNode &edited = edit().root.get(partsKey)->children[index];
    JsonNode *parameters = edited.get(group);
    if (!parameters || !parameters->scalar.isObject())
        parameters = &edited.put(group, JsonNode::object());
    if (changeHeight)
        parameters->put(heightKey, JsonNode(height));
    if (changeWidth)
        parameters->put(widthKey, JsonNode(widthBottom));
    return true;
}


int NativeBlueprintDocument::addStage(const QList<int> &indices, QString *error)
{
    if (error)
        error->clear();
    const JsonNode &root = m_storage->root;
    const QList<int> ordered = orderedIndexes(*root.get(partsKey), indices);
    if (ordered.isEmpty() && !indices.isEmpty()) {
        fail(error, QStringLiteral("零件索引超出蓝图范围。"));
        return -1;
    }
    JsonNode &edited = edit().root;
    JsonNode *stages = edited.get(stagesKey);
    if (!stages || stages->scalar.isNull())
        stages = &edited.put(stagesKey, JsonNode::array());

    const int index = static_cast<int>(stages->children.size());
    JsonNode stage = JsonNode::object();
    stage.put(stageIdKey, JsonNode(index + 1));
    JsonNode &stageParts = stage.put(partIndexesKey, JsonNode::array());
    for (int partIndex : ordered)
        stageParts.children.append(JsonNode(partIndex));
    stages->children.append(std::move(stage));
    numberStages(*stages);
    return index;
}

bool NativeBlueprintDocument::removeStage(int index, QString *error)
{
    if (error)
        error->clear();
    const JsonNode &root = m_storage->root;
    if (!at(root.get(stagesKey), index))
        return fail(error, QStringLiteral("分级索引超出蓝图范围。"));

    JsonNode &stages = *edit().root.get(stagesKey);
    stages.children.removeAt(index);
    numberStages(stages);
    return true;
}

bool NativeBlueprintDocument::moveStage(int from, int to, QString *error)
{
    if (error)
        error->clear();
    const JsonNode &root = m_storage->root;
    const JsonNode *stages = root.get(stagesKey);
    if (!at(stages, from) || !at(stages, to))
        return fail(error, QStringLiteral("分级索引超出蓝图范围。"));
    if (from != to) {
        JsonNode &edited = *edit().root.get(stagesKey);
        edited.children.move(from, to);
        numberStages(edited);
    }
    return true;
}

bool NativeBlueprintDocument::addStageParts(int index, const QList<int> &indices, QString *error)
{
    if (error)
        error->clear();
    const JsonNode &root = m_storage->root;
    const JsonNode *stage = editableStage(root, index, error);
    if (!stage)
        return false;
    const JsonNode &parts = *root.get(partsKey);
    QList<int> pending = orderedIndexes(parts, indices);
    if (pending.isEmpty())
        return indices.isEmpty() || fail(error, QStringLiteral("零件索引超出蓝图范围。"));

    if (const JsonNode *existing = stage->get(partIndexesKey)) {
        QSet<int> alreadyAssigned;
        for (const JsonNode &entry : existing->children) {
            const QJsonValue value = entry.scalar;
            const double id = value.toDouble(-1);
            if (id >= 0 && id < parts.children.size() && std::trunc(id) == id)
                alreadyAssigned.insert(static_cast<int>(id));
        }
        pending.removeIf([&alreadyAssigned](int partId) { return alreadyAssigned.contains(partId); });
    }
    if (pending.isEmpty())
        return true;

    JsonNode &edited = edit().root.get(stagesKey)->children[index];
    JsonNode *entries = edited.get(partIndexesKey);
    if (!entries || !entries->scalar.isArray())
        entries = &edited.put(partIndexesKey, JsonNode::array());
    for (int partIndex : pending)
        entries->children.append(JsonNode(partIndex));
    return true;
}

bool NativeBlueprintDocument::removeStageParts(int index, const QList<qint64> &indices, QString *error)
{
    if (error)
        error->clear();
    const JsonNode &root = m_storage->root;
    const JsonNode *stage = editableStage(root, index, error);
    if (!stage)
        return false;
    const JsonNode *entries = stage->get(partIndexesKey);
    if (!entries || !entries->scalar.isArray() || indices.isEmpty())
        return true;
    QSet<double> requested;
    for (qint64 partIndex : indices)
        requested.insert(static_cast<double>(partIndex));
    const auto remove = [&requested](const JsonNode &entry) {
        return entry.scalar.isDouble() && requested.contains(entry.scalar.toDouble());
    };
    if (std::none_of(entries->children.cbegin(), entries->children.cend(), remove))
        return true;
    edit().root.get(stagesKey)->children[index].get(partIndexesKey)->children.removeIf(remove);
    return true;
}

bool NativeBlueprintDocument::operator==(const NativeBlueprintDocument &other) const
{
    return m_storage == other.m_storage
        || (hasBom() == other.hasBom() && m_storage->root == other.m_storage->root);
}
