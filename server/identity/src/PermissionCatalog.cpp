#include "powercommscada/identity/PermissionCatalog.h"

#include <array>

namespace powercommscada::identity {
namespace {

// Engineering staging decisions/review/owner selection/draft preparation/whole verification reuse the complete
// engineering action set on one project role binding (including read endpoints).
// They grant neither trusted ownership mutation nor generation/publication authority.
// See docs/interfaces/接口行为与状态边界.md for the explicit action mapping.
constexpr std::array kPermissionKeys = {
    "workspace.ops.enter",
    "workspace.engineering.enter",
    "workspace.diagnostics.enter",
    "point.read",
    "screen.view",
    "alarm.read",
    "alarm.export",
    "alarm.ack",
    "alarm.shelve",
    "event.read",
    "event.export",
    "history.read", // Pump day queries require one binding covering both the device and its trusted feedback point.
    "history.export",
    "control.request",
    "control.read",
    "control.edit",
    "control.approve",
    "control.cancel",
    "control.release",
    "control.release.approve",
    "project.read",
    "project.edit",
    "equipment.read", // First slice: one project-scoped binding; no ancestor grants.
    "patrol.request",
    "equipment.edit", // Includes versioned auxiliary module presentation and explicit device-card configuration in the same draft directory.
    "equipment.template.read",
    "equipment.template.edit",
    "alarm.recovery.install",
    "history.retention.manage",
    "history.retention.execute",
    "project.structure.edit",
    "channel.edit", // Draft channel changes and engineering published-configuration reads; no runtime connection claim.
    "point.edit", // Draft point definitions, individual role-history policy reuse and engineering published input/history-configuration reads.
    "forwarding.read",
    "forwarding.edit",
    "forward.control.routes.read",
    "forward.control.routes.edit", // Includes staging recovery/import; never enables the runtime.
    "forward.control.routes.publish",
    "forward.control.routes.export",
    "forward.control.journal.export",
    "forward.control.journal.recover",
    "forward.mcp.manage", // Grants or revokes the local draft-only MCP binding.
    "screen.edit", // Includes moving equipment-associated elements; keeps the same scene CAS and publication authorization.
    "rule.edit", // Includes individual alarm policy edits and same-template role reuse; publication remains separate.
    "project.validate",
    "project.publish", // Includes authenticated actual_unknown reconciliation; no blind reactivation.
    "project.rollback",
    "project.export",
    "project.import",
    "backup.full.export",
    "backup.full.restore",
    "iam.user.read",
    "identity.password.change_self",
    "iam.user.manage",
    "iam.user.reset_password",
    "iam.member.manage",
    "iam.session.read",
    "iam.session.revoke",
    "iam.role.read",
    "iam.role.manage",
    "iam.import",
    "iam.export",
    "iam.system.manage",
    "iam.system.read",
    "secret.use",
    "secret.import",
    "secret.export",
    "diagnostics.read",
    "logs.read",
    "protocol.trace",
    "network.test",
    "channel.restart",
    "protocol.interrogate",
    "protocol.timeSync",
    "simulation.manage",
    "deployment.manage", // Includes the local auxiliary project rebuild at project scope.
    "system.info.read",
    "project.activate",
    "database.configure",
    // Both online records and receipt-bound verified originals; instance scope
    // remains an independent explicit action below. No archive export grant.
    "audit.read",
    "audit.export",
    "audit.instance.read",
    "audit.instance.export",
};

}  // namespace

const QSet<QString> &PermissionCatalog::knownPermissions()
{
    static const QSet<QString> permissions = [] {
        QSet<QString> result;
        result.reserve(static_cast<qsizetype>(kPermissionKeys.size()));
        for (const char *key : kPermissionKeys)
            result.insert(QString::fromLatin1(key));
        return result;
    }();
    return permissions;
}

bool PermissionCatalog::contains(QStringView permission)
{
    return knownPermissions().contains(permission.toString());
}

}  // namespace powercommscada::identity
