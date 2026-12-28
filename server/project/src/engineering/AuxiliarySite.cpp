#include "powercommscada/project/AuxiliarySite.h"
#include "powercommscada/equipment/EquipmentDirectory.h"

#include <QAnyStringView>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <type_traits>
#include <utility>

namespace powercommscada::project {
namespace {
constexpr int MaxModelBytes = 100 * 1024 * 1024;
constexpr int MaxSitesBytes = 128 * 1024 * 1024;
constexpr int MaxJsonBytes = 2 * 1024 * 1024;
constexpr int MaxNodes = 2048, MaxPrimitives = 2048, MaxArrays = 8192;
constexpr int MaxVertices = 4000000, MaxTriangles = 2000000;
constexpr auto Emissive = "KHR_materials_emissive_strength";

bool fail(QString *error, const QString &message)
{
    if (error) *error = message;
    return false;
}

bool only(const QJsonObject &o, std::initializer_list<const char *> keys)
{
    if (o.contains("name") && !o["name"].isString()) return false;
    for (auto it = o.begin(); it != o.end(); ++it) {
        const auto key = it.key();
        if (std::none_of(keys.begin(), keys.end(), [&](const char *k) { return key == QLatin1StringView(k); }))
            return false;
    }
    return true;
}

bool number(const QJsonValue &v, double low, double high)
{
    return v.isDouble() && v.toDouble() >= low && v.toDouble() <= high;
}

bool vector(const QJsonValue &v, int size, double low = -1e6, double high = 1e6)
{
    const auto array = v.toArray();
    if (array.size() != size) return false;
    for (const auto &n : array) if (!number(n, low, high)) return false;
    return true;
}

int integer(const QJsonValue &v, int fallback = -1)
{
    return v.isUndefined() ? fallback : v.toInt(-1);
}

bool reference(const QJsonValue &v, qsizetype size)
{
    const int index = integer(v);
    return index >= 0 && index < size;
}

bool material(const QJsonObject &m, bool emissive)
{
    if (!only(m, {"name","pbrMetallicRoughness","doubleSided","alphaMode","alphaCutoff","emissiveFactor","extensions"})
        || (m.contains("doubleSided") && !m["doubleSided"].isBool())
        || (m.contains("alphaMode") && m["alphaMode"] != "OPAQUE" && m["alphaMode"] != "BLEND" && m["alphaMode"] != "MASK")
        || (m.contains("alphaCutoff") && !number(m["alphaCutoff"], 0, 1))
        || (m.contains("emissiveFactor") && !vector(m["emissiveFactor"], 3, 0, 1))) return false;
    if (m.contains("pbrMetallicRoughness")) {
        const auto p = m["pbrMetallicRoughness"].toObject();
        if (!m["pbrMetallicRoughness"].isObject() || !only(p, {"baseColorFactor","metallicFactor","roughnessFactor"})
            || (p.contains("baseColorFactor") && !vector(p["baseColorFactor"], 4, 0, 1))
            || (p.contains("metallicFactor") && !number(p["metallicFactor"], 0, 1))
            || (p.contains("roughnessFactor") && !number(p["roughnessFactor"], 0, 1))) return false;
    }
    if (m.contains("extensions")) {
        const auto ext = m["extensions"].toObject();
        const auto light = ext[Emissive].toObject();
        if (!emissive || ext.size() != 1 || !ext[Emissive].isObject() || !only(light, {"emissiveStrength"})
            || (light.contains("emissiveStrength") && !number(light["emissiveStrength"], 0, 100))) return false;
    }
    return true;
}

bool transform(const QJsonObject &node)
{
    if (node.contains("matrix")) {
        if (node.contains("translation") || node.contains("rotation") || node.contains("scale")
            || !vector(node["matrix"], 16)) return false;
        const auto m = node["matrix"].toArray();
        for (int i = 0; i < 12; i += 4)
            if (m[i + 3] != 0 || (m[i] == 0 && m[i + 1] == 0 && m[i + 2] == 0)) return false;
        return m[15] == 1;
    }
    if (node.contains("translation") && !vector(node["translation"], 3)) return false;
    if (node.contains("scale")) {
        if (!vector(node["scale"], 3)) return false;
        for (const auto &n : node["scale"].toArray()) if (n == 0) return false;
    }
    if (node.contains("rotation")) {
        if (!vector(node["rotation"], 4)) return false;
        double norm = 0;
        for (const auto &n : node["rotation"].toArray()) norm += n.toDouble() * n.toDouble();
        if (std::abs(std::sqrt(norm) - 1) > 1e-3) return false;
    }
    return true;
}

// A node has a single parent. Multiple nodes may instantiate the same mesh.
bool visit(const QJsonArray &nodes, const QJsonValue &id, int depth, QSet<int> &seen, QVector<int> &uses)
{
    if (depth > 32 || !reference(id, nodes.size()) || seen.contains(id.toInt())) return false;
    seen.insert(id.toInt());
    const auto node = nodes[id.toInt()].toObject();
    if (!nodes[id.toInt()].isObject() || !only(node, {"name","mesh","children","translation","rotation","scale","matrix"})
        || !transform(node)) return false;
    if (node.contains("mesh")) {
        if (!reference(node["mesh"], uses.size())) return false;
        ++uses[node["mesh"].toInt()];
    }
    if (node.contains("children") && !node["children"].isArray()) return false;
    for (const auto &child : node["children"].toArray())
        if (!visit(nodes, child, depth + 1, seen, uses)) return false;
    return true;
}

struct View { int start, bytes, stride, target; };
struct Accessor { int start, stride, count, components, unit; int vertexLimit = 0; };

bool readLayout(const QJsonObject &root, int bytes, QVector<Accessor> &layout)
{
    const auto viewList = root["bufferViews"].toArray(), arrays = root["accessors"].toArray();
    if (viewList.isEmpty() || viewList.size() > MaxArrays || arrays.isEmpty() || arrays.size() > MaxArrays) return false;
    QVector<View> views;
    views.reserve(viewList.size());
    layout.reserve(arrays.size());
    int remaining = MaxModelBytes;
    for (const auto &v : viewList) {
        const auto o = v.toObject();
        View view{integer(o["byteOffset"], 0), integer(o["byteLength"]), integer(o["byteStride"], 0), integer(o["target"], 0)};
        if (!only(o, {"name","buffer","byteOffset","byteLength","byteStride","target"}) || o["buffer"] != 0
            || view.start < 0 || view.bytes <= 0 || view.bytes > remaining || view.start > bytes - view.bytes
            || (o.contains("byteStride") && (view.stride < 4 || view.stride > 252 || view.stride % 4))
            || (o.contains("target") && view.target != 34962 && view.target != 34963)) return false;
        remaining -= view.bytes;
        views.append(view);
    }
    for (const auto &entry : arrays) {
        const auto a = entry.toObject();
        if (!only(a, {"name","bufferView","byteOffset","componentType","type","count","normalized","min","max"})
            || !reference(a["bufferView"], views.size()) || (a.contains("normalized") && a["normalized"] != false)) return false;
        const auto &view = views.at(a["bufferView"].toInt());
        const int type = integer(a["componentType"]), count = integer(a["count"]), offset = integer(a["byteOffset"], 0);
        const bool indices = type == 5121 || type == 5123 || type == 5125;
        const int unit = type == 5121 ? 1 : type == 5123 ? 2 : 4;
        const int components = a["type"] == "SCALAR" ? 1 : a["type"] == "VEC2" ? 2 :
            a["type"] == "VEC3" ? 3 : a["type"] == "VEC4" ? 4 : 0;
        if (indices ? (components != 1 || view.stride || view.target == 34962) :
            (type != 5126 || components < 2 || view.target == 34963)) return false;
        const int width = unit * components, stride = view.stride ? view.stride : width;
        // Bound both multiplicands before using an offset or touching the BIN.
        if (count <= 0 || count > (indices ? MaxTriangles * 3 : MaxVertices) || offset < 0
            || offset % unit || view.start % unit || stride < width
            || offset > view.bytes - width - qint64(count - 1) * stride
            || (stride > width && (offset % stride + width > stride || (offset / stride + qint64(count)) * stride > view.bytes)))
            return false;
        for (const auto *key : {"min","max"}) {
            if (!a.contains(key)) continue;
            if (indices) {
                const auto values = a[key].toArray();
                if (values.size() != 1 || !reference(values.first(), MaxVertices)) return false;
            } else if (!vector(a[key], components)) return false;
        }
        if (a.contains("min") && a.contains("max"))
            for (int i = 0; i < components; ++i)
                if (a["min"].toArray()[i].toDouble() > a["max"].toArray()[i].toDouble()) return false;
        layout.append(Accessor{view.start + offset, stride, count, components, unit});
    }
    return true;
}

bool validValues(const Accessor &a, const char *bin)
{
    for (int i = 0; i < a.count; ++i) {
        const char *p = bin + a.start + i * a.stride;
        if (a.components == 1) {
            const auto index = a.unit == 1 ? quint32(quint8(*p)) :
                a.unit == 2 ? quint32(qFromLittleEndian<quint16>(p)) : qFromLittleEndian<quint32>(p);
            if (index >= quint32(a.vertexLimit)) return false;
        } else {
            for (int j = 0; j < a.components; ++j) {
                const auto bits = qFromLittleEndian<quint32>(p + 4 * j);
                float value;
                std::memcpy(&value, &bits, sizeof(value));
                if (!std::isfinite(value) || std::abs(value) > 1e6f) return false;
            }
        }
    }
    return true;
}

bool readMeshes(const QJsonArray &meshes, const QVector<int> &uses, int materials,
                QVector<Accessor> &layout, const char *bin)
{
    int primitives = MaxPrimitives, vertices = MaxVertices, triangles = MaxTriangles;
    for (int i = 0; i < meshes.size(); ++i) {
        const auto mesh = meshes[i].toObject();
        const auto parts = mesh["primitives"].toArray();
        if (!uses[i] || !only(mesh, {"name","primitives"}) || parts.isEmpty() || parts.size() > primitives / uses[i])
            return false;
        primitives -= int(parts.size()) * uses[i];
        for (const auto &entry : parts) {
            const auto part = entry.toObject(), attributes = part["attributes"].toObject();
            if (!only(part, {"attributes","indices","material","mode"}) || integer(part["mode"], 4) != 4
                || (part.contains("material") && !reference(part["material"], materials))
                || !only(attributes, {"POSITION","NORMAL","TEXCOORD_0","TEXCOORD_1","COLOR_0"})
                || !reference(attributes["POSITION"], layout.size())) return false;
            const int count = layout.at(attributes["POSITION"].toInt()).count;
            if (count > vertices / uses[i]) return false;
            vertices -= count * uses[i];
            const bool indexed = part.contains("indices");
            if (indexed && !reference(part["indices"], layout.size())) return false;
            const auto index = integer(part["indices"]);
            const int corners = indexed ? layout.at(index).count : count;
            if (corners % 3 || corners / 3 > triangles / uses[i]) return false;
            triangles -= corners / 3 * uses[i];
            // A shared index stream must fit the smallest referenced vertex array.
            if (indexed) {
                auto &a = layout[index];
                if (a.components != 1) return false;
                a.vertexLimit = a.vertexLimit ? std::min(a.vertexLimit, count) : count;
            }
            for (auto it = attributes.begin(); it != attributes.end(); ++it) {
                if (!reference(it.value(), layout.size())) return false;
                auto &a = layout[it.value().toInt()];
                const int width = it.key().startsWith("TEXCOORD_") ? 2 : 3;
                if (a.count != count || (a.components != width && !(it.key() == "COLOR_0" && a.components == 4)))
                    return false;
                a.vertexLimit = count;
            }
        }
    }
    // Check the complete draw budget before scanning each accessor just once.
    return std::all_of(layout.cbegin(), layout.cend(), [bin](const Accessor &a) {
        return a.vertexLimit && validValues(a, bin);
    });
}

bool gltf(const QJsonObject &root, const char *bin, int binBytes)
{
    if (!only(root, {"asset","scene","scenes","nodes","meshes","materials","buffers","bufferViews",
                     "accessors","extensionsUsed","extensionsRequired"}) || integer(root["scene"], 0) != 0) return false;
    const auto asset = root["asset"].toObject();
    if (!only(asset, {"version","minVersion","generator","copyright"}) || asset["version"] != "2.0"
        || (asset.contains("minVersion") && asset["minVersion"] != "2.0")
        || (asset.contains("generator") && !asset["generator"].isString())
        || (asset.contains("copyright") && !asset["copyright"].isString())) return false;
    for (const auto *key : {"extensionsUsed","extensionsRequired"}) {
        if (!root.contains(key)) continue;
        const auto extensions = root[key].toArray();
        if (!root[key].isArray() || extensions.size() > 1 || (!extensions.isEmpty() && extensions.first() != Emissive))
            return false;
    }
    const bool emissive = !root["extensionsUsed"].toArray().isEmpty();
    if (!emissive && !root["extensionsRequired"].toArray().isEmpty()) return false;
    const auto buffers = root["buffers"].toArray(), materials = root["materials"].toArray();
    if (buffers.size() != 1 || materials.size() > 128 || (root.contains("materials") && !root["materials"].isArray()))
        return false;
    const auto buffer = buffers.first().toObject();
    const int bytes = integer(buffer["byteLength"]);
    if (!only(buffer, {"name","byteLength"}) || bytes <= 0 || bytes > binBytes || binBytes - bytes > 3) return false;
    for (int i = bytes; i < binBytes; ++i) if (bin[i]) return false;
    for (const auto &m : materials) if (!m.isObject() || !material(m.toObject(), emissive)) return false;

    const auto scenes = root["scenes"].toArray(), nodes = root["nodes"].toArray(), meshes = root["meshes"].toArray();
    if (scenes.size() != 1 || nodes.isEmpty() || nodes.size() > MaxNodes || meshes.isEmpty() || meshes.size() > MaxPrimitives)
        return false;
    const auto scene = scenes.first().toObject();
    if (!only(scene, {"name","nodes"})) return false;
    QVector<int> uses(meshes.size(), 0);
    QSet<int> seen;
    for (const auto &id : scene["nodes"].toArray()) if (!visit(nodes, id, 1, seen, uses)) return false;
    QVector<Accessor> layout;
    return seen.size() == nodes.size() && readLayout(root, bytes, layout)
        && readMeshes(meshes, uses, int(materials.size()), layout, bin);
}

bool glb(const QByteArray &data)
{
    const auto word = [&](int offset) { return qFromLittleEndian<quint32>(data.constData() + offset); };
    if (data.size() < 36 || !data.startsWith("glTF") || word(4) != 2 || word(8) != quint32(data.size())
        || word(16) != 0x4e4f534a || word(12) > MaxJsonBytes || word(12) % 4) return false;
    const int jsonSize = int(word(12)), binStart = 28 + jsonSize;
    if (binStart >= data.size() || word(binStart - 4) != 0x004e4942
        || word(binStart - 8) != quint32(data.size() - binStart) || word(binStart - 8) % 4) return false;
    const auto json = QByteArray::fromRawData(data.constData() + 20, jsonSize);
    int depth = 0;
    bool quoted = false;
    for (int i = 0; i < jsonSize; ++i) {
        const auto c = json.at(i);
        if (quoted && c == '\\') { ++i; continue; }
        if (c == '"') quoted = !quoted;
        if (quoted) continue;
        if ((c == '[' || c == '{') && ++depth > 32) return false;
        if (c == ']' || c == '}') --depth;
    }
    const auto doc = QJsonDocument::fromJson(json);
    return doc.isObject() && gltf(doc.object(), data.constData() + binStart, int(data.size()) - binStart);
}

bool calibration(const QJsonObject &c)
{
    if (!only(c, {"origin","axis","east","north","height","distance","bearing"})
        || !vector(c["origin"], 3) || !vector(c["axis"], 3)
        || !number(c["east"], -1e8, 1e8) || !number(c["north"], -1e8, 1e8) || !number(c["height"], -1e8, 1e8)
        || !number(c["distance"], .001, 1e6) || !number(c["bearing"], 0, 360) || c["bearing"] == 360) return false;
    const auto a = c["origin"].toArray(), b = c["axis"].toArray();
    return std::hypot(a[0].toDouble() - b[0].toDouble(), a[2].toDouble() - b[2].toDouble()) >= 1e-6;
}

bool validName(const QJsonValue &value)
{
    if (!value.isString() || value.toStringView().size() > 4 * 96) return false;
    const auto name = value.toString();
    return !name.trimmed().isEmpty() && name.toUcs4().size() <= 96
        && std::none_of(name.begin(), name.end(), [](QChar c) { return c.category() == QChar::Other_Control; });
}

QString identifier(const QJsonValue &value)
{
    if (value.toStringView().size() > 64) return {};
    const auto id = value.toString();
    return equipment::isEquipmentIdentifier(id) ? id : QString{};
}

struct File {
    QJsonValue encoded;
    QByteArray digest;
    int bytes = 0;
};

bool readFile(const QJsonObject &asset, File &file, QString *error)
{
    file.encoded = asset["glbBase64"];
    const auto text = file.encoded.toStringView();
    const auto hash = asset["sha256"];
    if (hash.toStringView().size() != 64 || text.empty() || text.size() % 4
        || text.size() > ((MaxModelBytes + 2) / 3) * 4)
        return fail(error, QStringLiteral("现场模型摘要、编码或容量无效"));
    file.digest = hash.toString().toLatin1();
    if (!std::all_of(file.digest.cbegin(), file.digest.cend(), [](char c) {
        return (c >= 'a' && c <= 'f') || (c >= '0' && c <= '9');
    })) return fail(error, QStringLiteral("现场模型摘要格式无效"));

    // 100 MiB and 100 MiB + 1 have the same encoded length. Check the
    // padding and its unused bits before allocating a decoded buffer.
    const auto tail = text.last(4).toString().toLatin1();
    const auto last = QByteArray::fromBase64(tail, QByteArray::AbortOnBase64DecodingErrors);
    if (last.isEmpty() || last.toBase64() != tail)
        return fail(error, QStringLiteral("现场模型文件编码无效"));
    file.bytes = int((text.size() / 4 - 1) * 3 + last.size());
    if (file.bytes > MaxModelBytes) return fail(error, QStringLiteral("现场模型单个文件超过 100 MiB"));
    return true;
}

bool decode(const File &file, QByteArray *output, QString *error)
{
    // Parsed JSON typically stores Base64 as ASCII. Borrow that memory, and
    // bound temporary conversions for a string constructed in UTF-16.
    auto bytes = file.encoded.toStringView().visit([&](auto text) -> QByteArray {
        if constexpr (std::is_same_v<decltype(text), QStringView>) {
            QByteArray result;
            result.reserve(file.bytes);
            constexpr qsizetype Chunk = 1024 * 1024;
            for (qsizetype pos = 0; pos < text.size(); pos += Chunk) {
                const auto part = text.sliced(pos, std::min(Chunk, text.size() - pos));
                const auto decoded = QByteArray::fromBase64(part.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
                if (decoded.isEmpty()) return {};
                result.append(decoded);
            }
            return result;
        } else {
            const auto raw = QByteArray::fromRawData(reinterpret_cast<const char *>(text.data()), text.size());
            return QByteArray::fromBase64(raw, QByteArray::AbortOnBase64DecodingErrors);
        }
    });
    if (bytes.size() != file.bytes || QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex() != file.digest)
        return fail(error, QStringLiteral("现场模型文件编码或摘要不符"));
    if (!glb(bytes)) return fail(error, QStringLiteral("现场模型须为受支持的静态 GLB，且结构、索引和绘制数量符合限制"));
    if (output) *output = std::move(bytes);
    return true;
}

// Account for every occurrence, including repeated files, since each is
// persisted inline. Only decode once the whole directory fits the budget.
struct Inventory {
    int remaining = MaxSitesBytes;
    QSet<QString> stations, devices;
    QVector<File> files;

    bool add(const QJsonObject &asset, QString *error)
    {
        File file;
        if (!readFile(asset, file, error)) return false;
        if (file.bytes > remaining) return fail(error, QStringLiteral("现场模型文件合计超过 128 MiB"));
        remaining -= file.bytes;
        files.append(std::move(file));
        return true;
    }

    bool addScene(const QJsonObject &scene, QString *error)
    {
        if (!add(scene, error)) return false;
        if (!scene.contains("far")) return true;
        const auto far = scene["far"].toObject();
        if (!scene["far"].isObject() || !only(far, {"sha256","glbBase64"}))
            return fail(error, QStringLiteral("现场模型远景字段无效"));
        return add(far, error);
    }

    bool validateFiles(QString *error) const
    {
        for (const auto &file : files) if (!decode(file, nullptr, error)) return false;
        return true;
    }
};

bool collect(const QJsonObject &model, Inventory &inventory, QString *error)
{
    const auto station = identifier(model["stationId"]);
    if (!only(model, {"schemaVersion","stationId","name","sha256","glbBase64","calibration","anchors","far","zones"})
        || model["schemaVersion"] != 1 || station.isEmpty() || !validName(model["name"])
        || !calibration(model["calibration"].toObject()) || !model["anchors"].isArray() || model["anchors"].toArray().size() > 512)
        return fail(error, QStringLiteral("现场模型的站点、名称、标定或锚点数量无效"));
    if (inventory.stations.contains(station)) return fail(error, QStringLiteral("本站已有现场模型"));
    inventory.stations.insert(station);
    for (const auto &v : model["anchors"].toArray()) {
        const auto anchor = v.toObject();
        const auto id = identifier(anchor["equipmentId"]);
        if (!only(anchor, {"equipmentId","point"}) || id.isEmpty()
            || inventory.devices.contains(id) || !vector(anchor["point"], 3))
            return fail(error, QStringLiteral("现场模型设备锚点无效或重复"));
        inventory.devices.insert(id);
    }
    if (!inventory.addScene(model, error)) return false;
    const auto zones = model["zones"].toArray();
    if ((model.contains("zones") && !model["zones"].isArray()) || zones.size() > 12)
        return fail(error, QStringLiteral("现场模型分区无效或超过 12 个"));
    QSet<QString> ids;
    for (const auto &v : zones) {
        const auto zone = v.toObject();
        const auto id = identifier(zone["id"]);
        if (!only(zone, {"id","name","sha256","glbBase64","far"}) || id.isEmpty() || ids.contains(id)
            || !validName(zone["name"])) return fail(error, QStringLiteral("现场模型分区字段无效或标识重复"));
        ids.insert(id);
        if (!inventory.addScene(zone, error)) return false;
    }
    return true;
}
} // namespace

bool decodeAuxiliarySiteGlb(const QJsonObject &asset, QByteArray *bytes, QString *error)
{
    if (!bytes) return fail(error, QStringLiteral("缺少现场模型文件输出"));
    bytes->clear();
    File file;
    return readFile(asset, file, error) && decode(file, bytes, error);
}

bool validateAuxiliarySite(const QJsonObject &model, QString *error)
{
    Inventory inventory;
    return collect(model, inventory, error) && inventory.validateFiles(error);
}

bool validateAuxiliarySites(const QJsonObject &sites, QString *error)
{
    if (!only(sites, {"schemaVersion","models"}) || sites["schemaVersion"] != 1
        || !sites["models"].isArray() || sites["models"].toArray().size() > 8)
        return fail(error, QStringLiteral("现场模型目录版本、字段或站点数量无效"));
    Inventory inventory;
    for (const auto &v : sites["models"].toArray()) if (!collect(v.toObject(), inventory, error)) return false;
    return inventory.validateFiles(error);
}
} // namespace powercommscada::project
