function(powercommscada_add_module target_name module_dir)
    add_library(${target_name} STATIC
        include/powercommscada/${module_dir}/Module.h
        src/Module.cpp
    )
    target_include_directories(${target_name} PUBLIC include)
    target_link_libraries(${target_name} PUBLIC powercommscada_module_api)
endfunction()
