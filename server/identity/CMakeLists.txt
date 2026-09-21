powercommscada_add_module(powercommscada_identity identity)

target_sources(powercommscada_identity PRIVATE
    include/powercommscada/identity/Authorization.h
    include/powercommscada/identity/PermissionCatalog.h
    include/powercommscada/identity/WorkspaceAccess.h
    src/Authorization.cpp
    src/PermissionCatalog.cpp
    src/WorkspaceAccess.cpp
)
