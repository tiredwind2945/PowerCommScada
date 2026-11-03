powercommscada_add_module(powercommscada_identity identity)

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
