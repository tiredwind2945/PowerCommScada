add_subdirectory(forward)

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME powercommscada_instance_entry
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/acceptance/test_instance_entry.py"
            --binary "$<TARGET_FILE:powercommscada-server>")
    set_tests_properties(powercommscada_instance_entry PROPERTIES TIMEOUT 120 LABELS "deployment;sqlite;fault")
    foreach(_instance_check IN ITEMS host maintenance generation restore)
        add_test(NAME powercommscada_instance_${_instance_check}
            COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/packaging/product/tests/test_instance_${_instance_check}.py")
        set_tests_properties(powercommscada_instance_${_instance_check} PROPERTIES TIMEOUT 60 LABELS "backup;maintenance;fault")
    endforeach()
    add_test(NAME powercommscada_instance_backup_zip
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/packaging/product/tests/test_instance_backup.py")
    set_tests_properties(powercommscada_instance_backup_zip PROPERTIES TIMEOUT 60 LABELS "backup;package;fault")
    add_test(NAME powercommscada_instance_backup_storage
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/packaging/product/tests/test_instance_storage.py")
    set_tests_properties(powercommscada_instance_backup_storage PROPERTIES TIMEOUT 60 LABELS "backup;storage;fault")
    add_test(NAME powercommscada_instance_backup_tasks
        COMMAND "${Python3_EXECUTABLE}" -m unittest discover -s "${CMAKE_SOURCE_DIR}/packaging/product/tests" -p test_instance_tasks.py)
    set_tests_properties(powercommscada_instance_backup_tasks PROPERTIES TIMEOUT 60 LABELS "backup;storage;fault")
    add_test(NAME powercommscada_instance_sqlite_restore
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/packaging/product/tests/test_instance_sqlite_restore.py")
    set_tests_properties(powercommscada_instance_sqlite_restore PROPERTIES TIMEOUT 60 LABELS "backup;storage;fault")
    add_test(NAME powercommscada_instance_native_worker
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/packaging/product/tests/test_instance_native_worker.py")
    set_tests_properties(powercommscada_instance_native_worker PROPERTIES TIMEOUT 60 LABELS "backup;fault")
    add_test(NAME powercommscada_tool_capacity_baseline
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/acceptance/test_capacity_baseline_runner.py")
    set_tests_properties(powercommscada_tool_capacity_baseline PROPERTIES TIMEOUT 20 LABELS "capacity;tools")
    add_test(NAME powercommscada_tool_capacity_mysql
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/acceptance/test_capacity_mysql_runner.py")
    set_tests_properties(powercommscada_tool_capacity_mysql PROPERTIES TIMEOUT 20 LABELS "capacity;tools")
    add_test(NAME powercommscada_tool_open_loop_stages
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/acceptance/test_open_loop_stages.py")
    set_tests_properties(powercommscada_tool_open_loop_stages PROPERTIES TIMEOUT 20 LABELS "capacity;tools")
    add_test(NAME powercommscada_tool_realtime_sustained
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/acceptance/test_realtime_sustained_runner.py")
    set_tests_properties(powercommscada_tool_realtime_sustained PROPERTIES TIMEOUT 20 LABELS "capacity;tools")
    set(POWERCOMMSCADA_CONTRACT_PYTHON "${Python3_EXECUTABLE}" CACHE FILEPATH
        "Python interpreter with tests/contracts/requirements.txt for package schema tests")
    add_test(NAME powercommscada_contract_equipment_scope
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/contracts/test_equipment_scope_contract.py")
    add_test(NAME powercommscada_scope_commit_proxy
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/support/test_mysql_commit_proxy.py")
    set_tests_properties(powercommscada_scope_commit_proxy PROPERTIES TIMEOUT 15 LABELS "scope;fault;tcp")
    set(POWERCOMMSCADA_ACCEPTANCE_PYTHON "${Python3_EXECUTABLE}" CACHE FILEPATH
        "Python interpreter with cryptography and jsonschema for installed-package acceptance tools")
    foreach(_closure_tool IN ITEMS package_snapshot_runner unified_deployment_runner)
        add_test(NAME powercommscada_tool_${_closure_tool}
            COMMAND "${POWERCOMMSCADA_ACCEPTANCE_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/acceptance/test_${_closure_tool}.py")
        set_tests_properties(powercommscada_tool_${_closure_tool} PROPERTIES TIMEOUT 30 LABELS "deployment;tools")
    endforeach()
    add_test(NAME powercommscada_tool_installed_runtime
        COMMAND "${POWERCOMMSCADA_ACCEPTANCE_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/support/test_installed_runtime.py")
    add_test(NAME powercommscada_contract_unified_entry
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/contracts/test_unified_entry_deployment.py")
    add_test(NAME powercommscada_test_registration
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/contracts/test_test_registration.py" "${PROJECT_BINARY_DIR}")
    add_test(NAME powercommscada_tool_auxiliary_demo
        COMMAND "${POWERCOMMSCADA_ACCEPTANCE_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/acceptance/test_auxiliary_demo_runner.py")
    add_test(NAME powercommscada_tool_cad_conversion
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/ops/test_convert_cad_for_screens.py")
    add_test(NAME powercommscada_tool_template_cross_project
        COMMAND "${POWERCOMMSCADA_ACCEPTANCE_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/e2e/template-cross-project/test_driver.py")
    add_test(NAME powercommscada_contract_unbound_point
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_unbound_point.py")
    add_test(NAME powercommscada_contract_switch_state_semantics
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_switch_state_semantics.py")
    add_test(NAME powercommscada_contract_forwarding_source_page
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_forwarding_source_page.py")
    add_test(NAME powercommscada_contract_forwarding_configuration_capacity
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_forwarding_configuration_capacity.py")
    add_test(NAME powercommscada_contract_calculated_alarm
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_calculated_alarm.py")
    add_test(NAME powercommscada_contract_history_extensions
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_history_extensions.py")
    add_test(NAME powercommscada_contract_retention_tasks
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_retention_tasks.py")
    add_test(NAME powercomm_web_host_contract
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/contracts/test_web_host.py")
    add_test(NAME powercommscada_contract_deployment
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/contracts/test_deployment.py")
    set_tests_properties(powercommscada_contract_deployment PROPERTIES TIMEOUT 30)
    add_test(NAME powercommscada_contract_card_templates
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_card_templates.py")
    add_test(NAME powercommscada_contract_channel_connection_alarm
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_channel_connection_alarm.py")
    add_test(NAME powercommscada_contract_channel_state
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_channel_state.py")
    add_test(NAME powercommscada_contract_alarm_cross_point
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_alarm_cross_point.py")
    add_test(NAME powercommscada_contract_alarm_inhibition
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_alarm_inhibition.py")
    add_test(NAME powercommscada_contract_node_connection_alarm
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_node_connection_alarm.py")
    add_test(NAME powercommscada_contract_control_capabilities
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/validate_control_capabilities.py")
    add_test(NAME powercommscada_contract_device_operations
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/validate_device_operations.py")
    add_test(NAME powercommscada_contract_protocol_recovery
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_forward_protocol_recovery.py")
    add_test(NAME powercommscada_contract_monitoring_import
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_monitoring_import.py")
    add_test(NAME powercommscada_contract_state_defaults_page
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_state_defaults_page.py")
    add_test(NAME powercommscada_contract_engineering_setup
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_engineering_setup.py")
    add_test(NAME powercommscada_contract_cad_scenes
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_cad_scenes.py")
    add_test(NAME powercommscada_contract_collector
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_collector_contract.py")
    set_tests_properties(powercommscada_contract_collector PROPERTIES TIMEOUT 30 LABELS "screens;contract")
    add_test(NAME powercommscada_contract_package_v2
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_package_v2.py")
    set_tests_properties(powercommscada_contract_package_v2 PROPERTIES TIMEOUT 30)
    add_test(NAME powercommscada_contract_point_dependency_coverage
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_point_dependency_coverage.py")
    set_tests_properties(powercommscada_contract_point_dependency_coverage PROPERTIES TIMEOUT 30)
    add_test(NAME powercommscada_contract_recovery_isolation
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_recovery_isolation.py")
    set_tests_properties(powercommscada_contract_recovery_isolation PROPERTIES TIMEOUT 30)
    add_test(NAME powercommscada_contract_recovery_plan
        COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_recovery_plan.py")
    set_tests_properties(powercommscada_contract_recovery_plan PROPERTIES TIMEOUT 30)
    add_test(NAME powercommscada_contract_compatibility
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/contracts/test_compatibility.py")
    add_test(NAME powercomm_product_build
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/contracts/test_product_profiles.py"
            --build-dir "${PROJECT_BINARY_DIR}" --source-dir "${PROJECT_SOURCE_DIR}"
            --configuration "$<CONFIG>")
endif()


# 顶层测试目录（需求文档 §18）：单元、契约、集成、E2E、故障、性能。
add_subdirectory(unit)
add_subdirectory(integration)

find_program(POWERCOMMSCADA_NODE_EXECUTABLE node)
if(TARGET powercommscada_test_point_names AND POWERCOMMSCADA_NODE_EXECUTABLE)
    add_test(NAME powercommscada_point_name_parity COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/tests/support/verify_point_name_parity.mjs" "$<TARGET_FILE:powercommscada_test_point_names>")
    set_tests_properties(powercommscada_point_name_parity PROPERTIES TIMEOUT 60)
endif()
if(POWERCOMMSCADA_NODE_EXECUTABLE)
    add_test(NAME powercomm_web_module_boundaries
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/module-boundaries.test.mjs")
    set_tests_properties(powercomm_web_module_boundaries PROPERTIES TIMEOUT 30 LABELS "architecture;web")
    add_test(NAME powercommscada_web_monitoring_import
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/monitoring-import.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/monitoring-checks.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/equipment-render.test.mjs")
    add_test(NAME powercommscada_web_auxiliary_environment_overview
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/auxiliary-environment-overview.test.mjs")
    add_test(NAME powercommscada_web_auxiliary_summary
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/auxiliary-summary-client.test.mjs")
    add_test(NAME powercommscada_web_point_recognition
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/point-recognition.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/point-name-presentation.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/point-recognition-import-render.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/auxiliary-device-cards.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/auxiliary-overview-room-markers.test.mjs")
    add_test(NAME powercommscada_web_published_configuration
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/published-configuration.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/published-configuration-render.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/auxiliary-alarm-summary.test.mjs")
    add_test(NAME powercommscada_web_identity_administration
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/identity-admin.test.mjs")
    foreach(_data_web_test IN ITEMS model client live poll)
        add_test(NAME powercommscada_web_data_${_data_web_test}
            COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
                "${PROJECT_SOURCE_DIR}/web/tests/data-${_data_web_test}.test.mjs")
    endforeach()
    add_test(NAME powercommscada_web_communication_inputs
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${CMAKE_CURRENT_SOURCE_DIR}/web/test_communication_inputs.mjs")
    add_test(NAME powercommscada_web_channel_client
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/channel-client.test.mjs")
    add_test(NAME powercommscada_web_point_client
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/point-client.test.mjs")
    add_test(NAME powercommscada_web_screens_collector
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/web/tests/screens-collector.test.mjs")
    add_test(NAME powercommscada_web_screens_model
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-model.test.mjs")
    add_test(NAME powercommscada_web_screens_components
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-components.test.mjs")
    add_test(NAME powercommscada_web_screens_component_masters
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-component-instances.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-master-adopt.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-master-merge.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-master-updates.test.mjs")
    add_test(NAME powercommscada_web_screens_scheme_versions
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-scheme-compiler.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-scheme-layout.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-scheme-validation.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-scheme-versions.test.mjs")
    add_test(NAME powercommscada_web_screens_standard_schemes
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-standard-schemes.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-standard-layout.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-standard-update.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-standard-editor.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-standard-matching.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-standard-measurements.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-standard-points.test.mjs")
    add_test(NAME powercommscada_web_screens_power_analysis
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-power-analysis.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-power-network.test.mjs")
    add_test(NAME powercommscada_web_screens_graph_versions
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-graph-versions.test.mjs")
    add_test(NAME powercommscada_web_screens_station_split
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-station-split.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-station-template.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-station-book.test.mjs")
    add_test(NAME powercommscada_web_screens_station_wiring
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-station-audit.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-station-plan.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-station-data.test.mjs")
    add_test(NAME powercommscada_web_screens_primary_wiring
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-primary-layout.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-primary-direct.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-primary-reverse.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-primary-retarget.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-primary-sync.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-primary-update.test.mjs")
    add_test(NAME powercommscada_web_screens_equipment_model
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-equipment-audit.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-equipment-drawing.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-legacy-fidelity.test.mjs")
    add_test(NAME powercommscada_web_screens_electrical
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-electrical-graph.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-electrical-edit.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-legacy-conversion.test.mjs")
    add_test(NAME powercommscada_web_screens_dynamic_panels
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-display-rules.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-panel-data.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-scene-composition.test.mjs")
    add_test(NAME powercommscada_web_screens_isometric_model
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-isometric-model.test.mjs")
    add_test(NAME powercommscada_web_screens_isometric_render
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-isometric-render.test.mjs")
    add_test(NAME powercommscada_web_screens_monitoring_model
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-monitoring-model.test.mjs")
    add_test(NAME powercommscada_web_screens_monitoring_render
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-monitoring-render.test.mjs")
    add_test(NAME powercommscada_web_screens_monitoring_editor
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-monitoring-editor.test.mjs")
    add_test(NAME powercommscada_web_screens_live
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-live.test.mjs")
    add_test(NAME powercommscada_web_screens_geometry
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-geometry.test.mjs")
    add_test(NAME powercommscada_web_screens_wire_anchors
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-wire-anchors.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-wiring.test.mjs")
    add_test(NAME powercommscada_web_screens_line_tools
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-wire-operations.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-wire-routing.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-wire-editing.test.mjs")
    add_test(NAME powercommscada_web_screens_batch_tools
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-drawing-layers.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-array-copy.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-paint-tools.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/screens-bay-bindings.test.mjs")
    add_test(NAME powercommscada_web_screens_editing
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-editing.test.mjs")
    add_test(NAME powercommscada_web_screens_drawicon_geometry
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-drawicon-geometry.test.mjs")
    add_test(NAME powercommscada_web_screens_symbols
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-symbols.test.mjs")
    add_test(NAME powercommscada_web_screens_widgets
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-widgets.test.mjs")
    add_test(NAME powercommscada_web_screens_presentation
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/screens-presentation.test.mjs")
    add_test(NAME powercommscada_web_screens_measurements COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test "${PROJECT_SOURCE_DIR}/web/tests/screens-measurements.test.mjs")
    add_test(NAME powercommscada_web_rule_capacity COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test "${PROJECT_SOURCE_DIR}/web/tests/rule-capacity.test.mjs")
    add_test(NAME powercommscada_web_alarm_point_coverage COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test "${PROJECT_SOURCE_DIR}/web/tests/alarm-point-coverage.test.mjs")
    add_test(NAME powercommscada_web_alarms
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/alarms.test.mjs")
    add_test(NAME powercommscada_web_point_diagnostics
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/diagnostics.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/diagnostics-query.test.mjs"
            "${PROJECT_SOURCE_DIR}/web/tests/diagnostics-render.test.mjs")
    add_test(NAME powercommscada_web_engineering_setup
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test "${PROJECT_SOURCE_DIR}/web/tests/engineering-setup.test.mjs")
    add_test(NAME powercommscada_web_engineering_cad
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test "${PROJECT_SOURCE_DIR}/web/tests/engineering-cad.test.mjs")
    add_test(NAME powercommscada_web_dwg_conversion
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test "${PROJECT_SOURCE_DIR}/web/tests/dwg-conversion.test.mjs")
    add_test(NAME powercommscada_web_point_model
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/point-model.test.mjs")
    add_test(NAME powercommscada_web_binding_client
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/binding-client.test.mjs")
    add_test(NAME powercommscada_web_binding_model
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/binding-model.test.mjs")
    add_test(NAME powercommscada_web_publication_create
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/web/test_publication_create.js")
    add_test(NAME powercommscada_web_engineering_flow
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/web/test_engineering_flow.js")
    add_test(NAME powercommscada_web_engineering_policy_navigation
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/web/test_engineering_policy_navigation.js")
    add_test(NAME powercommscada_web_central_runtime_entry
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/web/test_central_runtime_entry.js")
    add_test(NAME powercommscada_web_publication_read_recovery
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/publication-read.test.mjs")
    add_test(NAME powercommscada_web_publication_runtime_navigation
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/web/test_publication_runtime_navigation.js")
    add_test(NAME powercommscada_web_publication_poll_recovery
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/web/test_publication_poll_recovery.js")
    add_test(NAME powercommscada_web_configuration_lifecycle
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/configuration-lifecycle.test.mjs")
    add_test(NAME powercommscada_web_configuration_recovery
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/configuration-recovery.test.mjs")
    add_test(NAME powercommscada_web_engineering_workflow
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" --test
            "${PROJECT_SOURCE_DIR}/web/tests/engineering-workflow.test.mjs")
    add_test(NAME powercommscada_web_workspace_home
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/web/test_workspace_home.js")
    add_test(NAME powercommscada_web_ops_monitor
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/web/test_ops_monitor.js")
endif()

if(Python3_Interpreter_FOUND)
    add_test(NAME powercommscada_contracts_identity_audit_v29
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/contracts/validate_identity_audit_v29.py")
    add_test(NAME powercommscada_contracts_audit_archive
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_audit_archive.py")
    add_test(NAME powercommscada_contracts_audit_retention
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_audit_retention.py")
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_test(NAME powercommscada_contracts_audit_spool
            COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_audit_spool.py")
        add_test(NAME powercommscada_contracts_audit_maintenance
            COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_audit_maintenance.py")
        set_tests_properties(powercommscada_contracts_audit_maintenance PROPERTIES TIMEOUT 30)
        add_test(NAME powercommscada_contracts_audit_archive_query
            COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_audit_archive_query.py"
                --binary "$<TARGET_FILE:powercommscada-audit-retention>"
                --fixture-binary "$<TARGET_FILE:powercommscada_audit_archive_query_fixture>")
        set_tests_properties(powercommscada_contracts_audit_archive_query PROPERTIES TIMEOUT 60)
        add_test(NAME powercommscada_contracts_audit_archive_set_query
            COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_audit_archive_set_query.py"
                --binary "$<TARGET_FILE:powercommscada-audit-retention>"
                --fixture-binary "$<TARGET_FILE:powercommscada_audit_archive_query_fixture>")
        set_tests_properties(powercommscada_contracts_audit_archive_set_query PROPERTIES TIMEOUT 60)
        add_test(NAME powercommscada_contracts_archived_receipt_read
            COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${PROJECT_SOURCE_DIR}/tests/contracts/test_archived_receipt_read.py"
                --binary "$<TARGET_FILE:powercommscada_unit_audit_archive_http_api>")
        set_tests_properties(powercommscada_contracts_archived_receipt_read PROPERTIES TIMEOUT 30)
    endif()
endif()

if(POWERCOMMSCADA_NODE_EXECUTABLE)
    add_test(NAME powercomm_web_host_resource_closure
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/web/scripts/verify-host-builds.mjs" "${POWERCOMM_WEB_OUTPUT}")
endif()

if(Python3_Interpreter_FOUND)
    add_test(NAME powercommscada_contracts_protocol_events COMMAND "${POWERCOMMSCADA_CONTRACT_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/contracts/test_protocol_events.py" "$<TARGET_FILE:powercommscada_unit_protocol_event_pipeline>")
    set_tests_properties(powercommscada_contracts_protocol_events PROPERTIES TIMEOUT 30 LABELS "protocol;contract")
endif()
