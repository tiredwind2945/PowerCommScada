#pragma once

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <utility>

// Shared delivery boundary only; neither host links the other host's business code.
namespace PowerComm::WebDelivery {

struct Asset {
    QByteArray mimeType;
    QByteArray bytes;
};

class WebBuildManifest final {
public:
    static bool safeUrl(const QString &url, bool allowApi = false) {
        if (!url.startsWith('/') || url.startsWith("//") || url.size() > 512
            || url.contains(QRegularExpression(QStringLiteral("[\\\\%?#\\x00-\\x20\\x7f]")))
            || (!allowApi && (url == "/api" || url.startsWith("/api/")))) return false;
        if (url == "/") return true;
        const auto parts = url.mid(1).split('/');
        for (const auto &part : parts)
            if (part.isEmpty() || part.startsWith('.')) return false;
        return true;
    }

    bool load(QString root, const QString &expectedHost, QString *error = nullptr) {
        m_assets.clear(); m_documents.clear(); m_modules.clear(); m_valid = false;
        const auto fail = [&] {
            if (error) *error = QStringLiteral("Web 资源清单或内容与当前宿主不匹配");
            return false;
        };
        const bool resourceRoot = root.startsWith(":/");
        if (expectedHost != "forwardLocal" && expectedHost != "scada") return fail();
        if (!resourceRoot) {
            if (QFileInfo(root).isSymLink()) return fail();
            root = QFileInfo(root).canonicalFilePath();
            if (root.isEmpty() || !QFileInfo(root).isDir()) return fail();
        }
        QFile manifest(root + "/web-build.json");
        if (!manifest.open(QIODevice::ReadOnly) || manifest.size() > 256 * 1024) return fail();
        QJsonParseError parse;
        const auto document = QJsonDocument::fromJson(manifest.readAll(), &parse);
        if (parse.error != QJsonParseError::NoError || !document.isObject()) return fail();
        const auto object = document.object();
        const QSet<QString> keys{"schemaVersion", "webContractVersion", "hostKind", "modules", "documentRoutes", "assets"};
        const auto objectKeys = object.keys();
        if (QSet<QString>(objectKeys.cbegin(), objectKeys.cend()) != keys
            || object.value("schemaVersion") != "1" || object.value("webContractVersion") != "1"
            || object.value("hostKind") != expectedHost || !object.value("modules").isArray()
            || !object.value("documentRoutes").isArray() || !object.value("assets").isArray()) return fail();
        const QSet<QString> common{"acquisition", "points", "forwarding", "configuration", "communication"};
        const QSet<QString> local{"localRuntime", "localLogs", "localQueues", "localStorage"};
        const QSet<QString> scada{"monitoring", "equipment", "screens", "alarms", "history", "control", "identity", "pointDiagnostics"};
        const auto allowed = common | (expectedHost == "forwardLocal" ? local : scada);
        for (const auto &value : object.value("modules").toArray()) {
            if (!value.isString() || !allowed.contains(value.toString()) || m_modules.contains(value.toString())) return fail();
            m_modules.append(value.toString());
        }
        const auto routes = object.value("documentRoutes").toArray();
        if (routes.isEmpty() || routes.size() > 64) return fail();
        const QSet<QString> allowedDocuments = expectedHost == "forwardLocal"
            ? QSet<QString>{"/", "/login", "/workspaces", "/acquisition", "/points", "/forwarding", "/communication", "/logs", "/configuration"}
            : QSet<QString>{"/", "/login", "/workspaces", "/ops", "/engineering", "/diagnostics", "/system-info", "/password"};
        for (const auto &value : routes) {
            if (!value.isString() || !safeUrl(value.toString()) || !allowedDocuments.contains(value.toString())
                || m_documents.contains(value.toString())) return fail();
            m_documents.append(value.toString());
        }
        if (!m_documents.contains("/")) return fail();
        const auto assets = object.value("assets").toArray();
        if (assets.isEmpty() || assets.size() > 2048) return fail();
        qint64 total = 0;
        for (const auto &entry : assets) {
            if (!entry.isObject()) return fail();
            const auto item = entry.toObject();
            const auto itemKeys = item.keys();
            if (QSet<QString>(itemKeys.cbegin(), itemKeys.cend()) != QSet<QString>{"url", "mimeType", "sha256"}) return fail();
            const QString url = item.value("url").toString();
            const QString mime = item.value("mimeType").toString();
            const QString digest = item.value("sha256").toString();
            if (!safeUrl(url) || (url != "/index.html" && !url.startsWith("/assets/")) || m_assets.contains(url)
                || (m_documents.contains(url) && url != "/index.html")
                || !QRegularExpression("^[a-zA-Z0-9.+-]+/[a-zA-Z0-9.+-]+(?:; charset=utf-8)?$").match(mime).hasMatch()
                || !QRegularExpression("^[a-f0-9]{64}$").match(digest).hasMatch()) return fail();
            QString filePath = root + url;
            if (!resourceRoot) {
                const QFileInfo info(filePath);
                const QString canonical = info.canonicalFilePath();
                if (info.isSymLink() || !info.isFile() || !canonical.startsWith(root + '/')) return fail();
                filePath = canonical;
            }
            QFile file(filePath);
            if (!file.open(QIODevice::ReadOnly) || file.size() > 16 * 1024 * 1024) return fail();
            total += file.size();
            if (total > 128 * 1024 * 1024) return fail();
            auto bytes = file.readAll();
            if (QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex() != digest.toLatin1()) return fail();
            m_assets.insert(url, {mime.toUtf8(), std::move(bytes)});
        }
        if (!m_assets.contains("/index.html") || !m_assets.value("/index.html").mimeType.startsWith("text/html")) return fail();
        m_valid = true;
        return true;
    }

    bool valid() const { return m_valid; }
    const QStringList &documentRoutes() const { return m_documents; }
    const QStringList &modules() const { return m_modules; }
    const QHash<QString, Asset> &assets() const { return m_assets; }
    const Asset *find(const QString &url) const {
        if (!m_valid || !safeUrl(url)) return nullptr;
        const QString key = m_documents.contains(url) ? QStringLiteral("/index.html") : url;
        const auto found = m_assets.constFind(key);
        return found == m_assets.cend() ? nullptr : &found.value();
    }

private:
    bool m_valid = false;
    QStringList m_documents;
    QStringList m_modules;
    QHash<QString, Asset> m_assets;
};

} // namespace PowerComm::WebDelivery
