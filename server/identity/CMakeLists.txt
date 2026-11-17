powercommscada_add_module(powercommscada_identity identity)

set(_audit_schema "${PROJECT_SOURCE_DIR}/contracts/audit/v1/audit-event.schema.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_audit_schema}")
file(READ "${_audit_schema}" POWERCOMM_AUDIT_SCHEMA)
configure_file(src/audit/AuditSchema.h.in generated/AuditSchema.h @ONLY)
set(_audit_classification "${PROJECT_SOURCE_DIR}/contracts/audit/v1/classification.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_audit_classification}")
file(READ "${_audit_classification}" POWERCOMM_AUDIT_CLASSIFICATION)
configure_file(src/audit/AuditClassificationData.h.in generated/AuditClassificationData.h @ONLY)
target_include_directories(powercommscada_identity PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

add_library(powercommscada_local_forward_identity STATIC
    include/powercommscada/identity/LocalForwardIdentityBackend.h
    src/LocalForwardIdentityBackend.cpp)
target_include_directories(powercommscada_local_forward_identity PUBLIC include)
target_link_libraries(powercommscada_local_forward_identity PUBLIC powercommscada_identity Qt6::Core)

target_sources(powercommscada_identity PRIVATE
    include/powercommscada/identity/ForwardNodeTrust.h
    src/ForwardNodeTrust.cpp
    include/powercommscada/identity/Authorization.h
    include/powercommscada/identity/AuthorizationMutationFence.h
    include/powercommscada/identity/AuthorizationModels.h
    include/powercommscada/identity/ScopeGraph.h
    include/powercommscada/identity/AuthenticationService.h
    include/powercommscada/identity/AuthenticationWorker.h
    include/powercommscada/identity/IdentityBackend.h
    include/powercommscada/identity/IAuthorizationRepository.h
    include/powercommscada/identity/IIdentityRepository.h
    include/powercommscada/identity/ISessionRepository.h
    include/powercommscada/identity/IdentityAccount.h
    include/powercommscada/identity/IdentityAdministration.h
    include/powercommscada/identity/LoginAttemptLimiter.h
    include/powercommscada/identity/PasswordHasher.h
    include/powercommscada/identity/PasswordPolicy.h
    include/powercommscada/identity/PasswordChangeService.h
    include/powercommscada/identity/PasswordVerificationExecutor.h
    include/powercommscada/identity/Session.h
    include/powercommscada/identity/SessionService.h
    include/powercommscada/identity/PermissionCatalog.h
    include/powercommscada/identity/WorkspaceAccess.h
    include/powercommscada/identity/UserLookupService.h
    include/powercommscada/identity/ProjectDirectoryService.h
    src/Authorization.cpp
    src/AuthorizationModels.cpp
    src/ScopeGraph.cpp
    src/AuthenticationService.cpp
    src/AuthenticationWorker.cpp
    src/IdentityAccount.cpp
    include/powercommscada/identity/audit/AuditContext.h
    include/powercommscada/identity/audit/AuditEvent.h
    include/powercommscada/identity/audit/AuditWriter.h
    src/audit/AuditWriter.cpp
    src/audit/AuditClassification.cpp
    src/audit/AuditRetention.cpp
    src/audit/AuditArchiveQuery.cpp
    src/audit/ArchivedAuditEvidence.cpp
    src/IdentityAdministration.cpp
    src/LoginAttemptLimiter.cpp
    src/PasswordHasher.cpp
    src/PasswordFutureWait.h
    src/PasswordPolicy.cpp
    src/PasswordChangeService.cpp
    src/PasswordVerificationExecutor.cpp
    src/Session.cpp
    src/SessionService.cpp
    src/PermissionCatalog.cpp
    src/WorkspaceAccess.cpp
    src/UserLookupService.cpp
    src/ProjectDirectoryService.cpp
)

target_link_libraries(powercommscada_identity
    PUBLIC powercommscada_persistence
    PRIVATE Qt6::Network)
