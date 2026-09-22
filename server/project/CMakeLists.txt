powercommscada_add_module(powercommscada_project project)

target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/IProjectRepository.h
    include/powercommscada/project/AuthorizationPackageCodec.h
    include/powercommscada/project/IdentityPackageCodec.h
    include/powercommscada/project/PackageImportWorkflow.h
    include/powercommscada/project/PackageManifest.h
    include/powercommscada/project/PackageParticipantRegistry.h
    include/powercommscada/project/Project.h
    include/powercommscada/project/ProjectPackageCodec.h
    include/powercommscada/project/ReferenceRewriteMap.h
    src/PackageParticipantRegistry.cpp
    src/AuthorizationPackageCodec.cpp
    src/IdentityPackageCodec.cpp
    src/PackageImportWorkflow.cpp
    src/PackageManifest.cpp
    src/Project.cpp
    src/ProjectPackageCodec.cpp
    src/ReferenceRewriteMap.cpp
)

target_link_libraries(powercommscada_project
    PUBLIC powercommscada_persistence powercommscada_identity)
