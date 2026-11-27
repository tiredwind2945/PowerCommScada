#include "powercommscada/project/ForwardConfigurationCapture.h"
#include "powercommscada/project/ChannelPackageCodec.h"
#include "powercommscada/project/LogicalPointPackageCodec.h"
#include "powercommscada/project/ProjectRevisionPackageCodec.h"
#include "powercommscada/project/ForwardingConfigurationPackageCodec.h"
#include "powercommscada/project/EquipmentDirectoryPackageCodec.h"
#include "powercommscada/project/EquipmentScopePackageCodec.h"
#include "powercommscada/project/AlarmRulePackageCodec.h"
#include "powercommscada/project/CalculationConfigurationPackageCodec.h"
#include "powercommscada/project/ControlPackageCodec.h"
#include "powercommscada/project/ScreenScenePackageCodec.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTemporaryFile>
#include <filesystem>
#include <algorithm>

namespace powercommscada::project {
namespace {
constexpr quint64 MaximumDecodedCharge = 1024ULL * 1024 * 1024;
constexpr quint64 MaximumFileBytes = 512ULL * 1024 * 1024;
constexpr qsizetype MaximumRecordBytes = 200 * 1024 * 1024;
constexpr quint64 MaximumRecords = 405000;
QByteArray magic(bool auxiliary) {
    return auxiliary ? QByteArrayLiteral("POWERCOMMSCADA-AUXILIARY-PROJECT-1\n")
                     : QByteArrayLiteral("POWERCOMMSCADA-FORWARD-CONFIG-1\n");
}
bool fail(QString *error, const char *code) {
    if (error) *error = QString::fromLatin1(code);
    return false;
}
bool id(const QString &value) {
    static const QRegularExpression expression(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return expression.match(value).hasMatch();
}
QByteArray json(const QJsonObject &value) {
    return QJsonDocument(value).toJson(QJsonDocument::Compact);
}
}

bool ForwardConfigurationCaptureControl::check(QString *error) const {
    try {
        if (isCancelled && isCancelled()) return fail(error, "FORWARD_CAPTURE_CANCELLED");
        if (deadline.hasExpired()) return fail(error, "FORWARD_CAPTURE_TIMEOUT");
        if (!authorize) return fail(error, "FORWARD_CAPTURE_AUTHORIZATION_REQUIRED");
        if (!authorize(error)) return fail(error, "FORWARD_CAPTURE_AUTHORIZATION_REVOKED");
        if (isCancelled && isCancelled()) return fail(error, "FORWARD_CAPTURE_CANCELLED");
        if (deadline.hasExpired()) return fail(error, "FORWARD_CAPTURE_TIMEOUT");
        return true;
    } catch (...) { return fail(error, "FORWARD_CAPTURE_AUTHORIZATION_FAILED"); }
}

bool writeForwardConfigurationCapture(QStringView path, const ForwardBackupInventory &inventory,
    const ForwardConfigurationCaptureMetadata &metadata, const ForwardConfigurationCaptureControl &control,
    QString *error)
{
    if (error) error->clear();
    const auto Magic = magic(control.auxiliary);
    if (control.auxiliary != inventory.auxiliary.has_value()) return fail(error, "BACKUP_BUSINESS_MISMATCH");
    if (!control.check(error) || !validateForwardBackupInventory(inventory, error)) return false;
    if (!id(metadata.packageId) || !id(metadata.sourceDeploymentId) || !id(metadata.sourceIdentityDomainId)
        || metadata.producerVersion.trimmed().isEmpty() || metadata.producerVersion.size() > 64
        || metadata.authzVersion.trimmed().isEmpty() || metadata.authzVersion.size() > 32
        || !metadata.snapshotTimeUtc.isValid()) return fail(error, "FORWARD_CAPTURE_METADATA_INVALID");
    const QFileInfo target(path.toString());
    if (!target.isAbsolute() || target.exists() || target.isSymLink() || !target.dir().exists())
        return fail(error, "FORWARD_CAPTURE_DESTINATION_INVALID");
    QTemporaryFile file(target.dir().filePath(QStringLiteral(".forward-config-XXXXXX")));
    if (!file.open() || !file.setPermissions(QFile::ReadOwner | QFile::WriteOwner))
        return fail(error, "FORWARD_CAPTURE_STAGING_FAILED");
    QCryptographicHash hash(QCryptographicHash::Sha256);
    quint64 total = 0, count = 0, charged = 0;
    auto append = [&](const QByteArray &line, bool record) {
        if (!control.check(error)) return false;
        if (line.isEmpty() || line.size() > MaximumRecordBytes || line.contains('\n')
            || quint64(line.size()) + 1 > MaximumFileBytes - total)
            return fail(error, "FORWARD_CAPTURE_SIZE_LIMIT");
        if (record && (count >= MaximumRecords || quint64(line.size()) + 1 > (MaximumDecodedCharge - charged) / 3))
            return fail(error, "FORWARD_CAPTURE_DECODE_LIMIT");
        if (record) { ++count; charged += (quint64(line.size()) + 1) * 3; }
        const auto bytes = line + '\n'; total += quint64(bytes.size()); hash.addData(bytes);
        return file.write(bytes) == bytes.size() || fail(error, "FORWARD_CAPTURE_WRITE_FAILED");
    };
    if (file.write(Magic) != Magic.size()) return fail(error, "FORWARD_CAPTURE_WRITE_FAILED");
    hash.addData(Magic); total += quint64(Magic.size());
    const QJsonObject header{{"recordType", "forwardConfigurationHeader"}, {"formatVersion", 1},
        {"packageId", metadata.packageId}, {"producerVersion", metadata.producerVersion},
        {"sourceDeploymentId", metadata.sourceDeploymentId}, {"sourceIdentityDomainId", metadata.sourceIdentityDomainId},
        {"authzVersion", metadata.authzVersion}, {"projectId", inventory.project.projectId},
        {"revisionId", inventory.revision.revisionId}, {"snapshotTimeUtc", metadata.snapshotTimeUtc.toUTC().toString(Qt::ISODateWithMs)}};
    if (!append(json(header), false)) return false;
    auto revision = inventory.revision;
    revision.forwardRuntimeModelJson.clear(); revision.forwardRuntimeModelSha256.clear();
    revision.forwardRuntimeSourceRowVersion = 0;
    if (!append(ProjectPackageCodec::encode(inventory.project), true)
        || !append(ProjectRevisionPackageCodec::encode(revision), true)
        || !append(EngineeringSetupPackageCodec::encode(inventory.setup), true)) return false;
    for (const auto &channel : inventory.channels)
        if (!append(ChannelPackageCodec::encode(channel), true)) return false;
    for (const auto &point : inventory.points)
        if (!append(LogicalPointPackageCodec::encode(point), true)) return false;
    for (const auto &baseline : inventory.baselines)
        if (!append(EngineeringPointBaselinePackageCodec::encode(baseline), true)) return false;
    if (inventory.forwarding && !append(ForwardingConfigurationPackageCodec::encode(*inventory.forwarding), true)) return false;
    if (inventory.directory && !append(EquipmentDirectoryPackageCodec::encode(*inventory.directory), true)) return false;
    if (inventory.assignments) {
        auto sorted = *inventory.assignments;
        std::sort(sorted.assignments.begin(),sorted.assignments.end(),[](const auto &a,const auto &b){return a.pointId<b.pointId;});
        if (sorted.assignments.isEmpty()) {
            if (!append(PointAssignmentPackageCodec::encode(sorted), true)) return false;
        } else {
            const int total=sorted.assignments.size();
            for(int offset=0;offset<total;offset+=500) {
                auto page=sorted;page.assignments=sorted.assignments.mid(offset,500);
                if(!append(PointAssignmentSegmentPackageCodec::encode({std::move(page),offset/500,total}),true))return false;
            }
        }
    }
    if (inventory.auxiliary) {
        const auto &aux = *inventory.auxiliary;
        for (const auto &screen : aux.screens)
            if (!append(ScreenScenePackageCodec::encode(screen, PackageCoverage::FullBackup), true)) return false;
        for (const auto &rule : aux.alarms)
            if (!append(AlarmRulePackageCodec::encode(rule, PackageCoverage::FullBackup), true)) return false;
        if (aux.controls && !append(ControlTargetPackageCodec::encode(*aux.controls), true)) return false;
        if (aux.calculations && !append(CalculationConfigurationPackageCodec::encode(*aux.calculations), true)) return false;
    }
    const auto footer = json({{"recordType", "forwardConfigurationEnd"}, {"recordCount", QString::number(count)},
                              {"sha256", QString::fromLatin1(hash.result().toHex())}}) + '\n';
    if (quint64(footer.size()) > MaximumFileBytes - total || file.write(footer) != footer.size() || !file.flush())
        return fail(error, "FORWARD_CAPTURE_WRITE_FAILED");
    // Verify the actual bytes before making the destination visible.
    ForwardBackupInventory verified;
    if (!readForwardConfigurationCapture(file, control, &verified, error) || !control.check(error)) return false;
    std::error_code code;
    std::filesystem::create_hard_link(std::filesystem::u8path(file.fileName().toUtf8().constData()),
        std::filesystem::u8path(target.absoluteFilePath().toUtf8().constData()), code);
    if (code) return fail(error, "FORWARD_CAPTURE_COMMIT_FAILED");
    return true;
}

bool readForwardConfigurationCapture(QIODevice &source, const ForwardConfigurationCaptureControl &control,
    ForwardBackupInventory *out, QString *error)
{
    if (error) error->clear();
    if (!out) return fail(error, "FORWARD_CAPTURE_OUTPUT_REQUIRED");
    *out = {};
    const auto Magic = magic(control.auxiliary);
    if (!control.check(error)) return false;
    if (!source.isOpen() || !source.isReadable() || source.isSequential() || !source.seek(0)
        || source.size() < Magic.size() || quint64(source.size()) > MaximumFileBytes)
        return fail(error, "FORWARD_CAPTURE_SOURCE_INVALID");
    if (source.read(Magic.size()) != Magic) return fail(error, "FORWARD_CAPTURE_FORMAT_INVALID");
    QCryptographicHash hash(QCryptographicHash::Sha256); hash.addData(Magic);
    auto headerLine = source.readLine(4097);
    if (headerLine.size() > 4096 || !headerLine.endsWith('\n')) return fail(error, "FORWARD_CAPTURE_HEADER_INVALID");
    hash.addData(headerLine);
    const auto header = QJsonDocument::fromJson(headerLine).object();
    if (header.size() != 10 || header.value("recordType") != "forwardConfigurationHeader" || header.value("formatVersion") != 1
        || !id(header.value("packageId").toString()) || !id(header.value("sourceDeploymentId").toString())
        || !id(header.value("sourceIdentityDomainId").toString()) || !id(header.value("projectId").toString())
        || !id(header.value("revisionId").toString()) || header.value("producerVersion").toString().trimmed().isEmpty()
        || header.value("producerVersion").toString().size() > 64 || header.value("authzVersion").toString().trimmed().isEmpty()
        || header.value("authzVersion").toString().size() > 32
        || !QDateTime::fromString(header.value("snapshotTimeUtc").toString(), Qt::ISODateWithMs).isValid())
        return fail(error, "FORWARD_CAPTURE_HEADER_INVALID");
    ForwardBackupInventory candidate;
    if (control.auxiliary) candidate.auxiliary.emplace();
    bool projectSeen = false, revisionSeen = false, setupSeen = false, forwardingSeen = false, directorySeen = false, assignmentsSeen = false, ended = false;
    int nextSegment = 0, expectedAssignments = 0;
    quint64 charged = 0, count = 0;
    while (!source.atEnd()) {
        if (!control.check(error)) return false;
        const auto line = source.readLine(MaximumRecordBytes + 2);
        if (line.isEmpty() || line.size() > MaximumRecordBytes + 1 || !line.endsWith('\n'))
            return fail(error, "FORWARD_CAPTURE_RECORD_INVALID");
        const auto object = QJsonDocument::fromJson(line).object();
        const auto type = object.value("recordType").toString();
        if (type == u"forwardConfigurationEnd") {
            const auto digest = object.value("sha256").toString().toLatin1();
            if (object.size() != 3 || object.value("recordCount").toString() != QString::number(count)
                || digest != hash.result().toHex() || !source.atEnd())
                return fail(error, "FORWARD_CAPTURE_DIGEST_INVALID");
            ended = true; break;
        }
        if (++count > MaximumRecords || quint64(line.size()) > (MaximumDecodedCharge - charged) / 3)
            return fail(error, "FORWARD_CAPTURE_DECODE_LIMIT");
        charged += quint64(line.size()) * 3; hash.addData(line);
        constexpr auto mode = ProjectPackageImportMode::BackupRestore;
        if (type == u"project" && !projectSeen) {
            projectSeen = true; if (!ProjectPackageCodec::decode(line, mode, {}, &candidate.project, error)) return false;
        } else if (type == u"projectRevision" && !revisionSeen) {
            revisionSeen = true; if (!ProjectRevisionPackageCodec::decode(line, mode, {}, &candidate.revision, error)) return false;
        } else if (type == u"engineeringSetup" && !setupSeen) {
            setupSeen = true; if (!EngineeringSetupPackageCodec::decode(line, mode, {}, &candidate.setup, error)) return false;
        } else if (type == u"channel") {
            Channel value; if (!ChannelPackageCodec::decode(line, mode, {}, &value, error)) return false;
            candidate.channels.append(std::move(value));
        } else if (type == u"logicalPoint" && candidate.points.size() < MaximumForwardEngineeringRows) {
            LogicalPoint value; if (!LogicalPointPackageCodec::decode(line, mode, {}, &value, error)) return false;
            candidate.points.append(std::move(value));
        } else if (type == u"engineeringPointBaseline" && candidate.baselines.size() < MaximumForwardEngineeringRows) {
            EngineeringPointBaseline value; if (!EngineeringPointBaselinePackageCodec::decode(line, mode, {}, &value, error)) return false;
            candidate.baselines.append(std::move(value));
        } else if (type == u"forwardingConfiguration" && !forwardingSeen) {
            forwardingSeen = true; ForwardingConfigurationRecord value;
            if (!ForwardingConfigurationPackageCodec::decode(line, mode, {}, &value, error)) return false;
            candidate.forwarding = std::move(value);
        } else if (type == u"equipmentDirectory" && !directorySeen) {
            directorySeen = true; equipment::EquipmentDirectoryRecord value;
            if (!EquipmentDirectoryPackageCodec::decode(line,mode,{},&value,error))return false;
            candidate.directory=std::move(value);
        } else if (type == u"pointAssignments" && !assignmentsSeen && !nextSegment) {
            assignmentsSeen = true; equipment::PointAssignmentRecord value;
            if(!PointAssignmentPackageCodec::decode(line,mode,{},&value,error)||!value.assignments.isEmpty())return fail(error,"FORWARD_CAPTURE_RECORD_INVALID");
            candidate.assignments=std::move(value);
        } else if (type == u"pointAssignmentsSegment" && !assignmentsSeen) {
            PointAssignmentSegment segment;
            if(!PointAssignmentSegmentPackageCodec::decode(line,mode,{},&segment,error)||segment.index!=nextSegment)
                return fail(error,"FORWARD_CAPTURE_RECORD_INVALID");
            if(nextSegment==0) {
                expectedAssignments=segment.totalCount;candidate.assignments=segment.record;
            } else {
                if(!candidate.assignments||segment.totalCount!=expectedAssignments
                    ||segment.record.projectId!=candidate.assignments->projectId||segment.record.revisionId!=candidate.assignments->revisionId
                    ||segment.record.rowVersion!=candidate.assignments->rowVersion)return fail(error,"FORWARD_CAPTURE_RECORD_INVALID");
                candidate.assignments->assignments.append(segment.record.assignments);
            }
            ++nextSegment;
            if(candidate.assignments->assignments.size()==expectedAssignments)assignmentsSeen=true;
        } else if (candidate.auxiliary && type == u"screenScene" && candidate.auxiliary->screens.size() < screens::MaximumRevisionScreens) {
            screens::ScreenSceneRecord value;
            if (!ScreenScenePackageCodec::decode(line, mode, {}, &value, error)) return false;
            candidate.auxiliary->screens.append(std::move(value));
        } else if (candidate.auxiliary && type == u"alarmRule" && candidate.auxiliary->alarms.size() < alarm::MaximumRevisionAlarmRules) {
            alarm::AlarmRuleRecord value;
            if (!AlarmRulePackageCodec::decode(line, mode, {}, &value, error)) return false;
            candidate.auxiliary->alarms.append(std::move(value));
        } else if (candidate.auxiliary && type == u"controlTargets" && !candidate.auxiliary->controls) {
            control::ControlTargetSet value;
            if (!ControlTargetPackageCodec::decode(line, mode, {}, &value, error)) return false;
            candidate.auxiliary->controls = std::move(value);
        } else if (candidate.auxiliary && type == u"calculationConfiguration" && !candidate.auxiliary->calculations) {
            CalculationConfigurationRecord value;
            if (!CalculationConfigurationPackageCodec::decode(line, mode, {}, &value, error)) return false;
            candidate.auxiliary->calculations = std::move(value);
        } else return fail(error, "FORWARD_CAPTURE_RECORD_INVALID");
    }
    if (!ended || !projectSeen || !revisionSeen || !setupSeen || (nextSegment && !assignmentsSeen)
        || header.value("projectId").toString() != candidate.project.projectId
        || header.value("revisionId").toString() != candidate.revision.revisionId
        || !candidate.revision.forwardRuntimeModelJson.isEmpty()
        || !candidate.revision.forwardRuntimeModelSha256.isEmpty() || candidate.revision.forwardRuntimeSourceRowVersion)
        return fail(error, "FORWARD_CAPTURE_SCOPE_INVALID");
    if (!validateForwardBackupInventory(candidate, error) || !control.check(error)) return false;
    *out = std::move(candidate);
    return true;
}
} // namespace powercommscada::project
