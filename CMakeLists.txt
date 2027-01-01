cmake_minimum_required(VERSION 3.21)
project(Workbench VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Network Sql Widgets)

add_library(workbench_core
    libs/core/src/workbench.cpp
    libs/core/src/store.cpp
    libs/core/src/gateway.cpp
    libs/core/src/workspace.cpp
    libs/core/src/prompt_builder.cpp
    libs/core/src/credential_store.cpp
    libs/core/src/workflow.cpp
    libs/core/src/workflow_run.cpp
    libs/core/src/workflow_execution.cpp
    libs/core/include/workbench/workflow_run.hpp
    libs/core/src/file_write_coordinator.cpp
    libs/core/src/runtime_layout.cpp
    libs/core/src/history_window.cpp
    libs/core/src/model_catalog.cpp
    libs/core/include/workbench/workbench.hpp
    libs/core/include/workbench/workflow.hpp
    libs/core/include/workbench/file_write_coordinator.hpp
    libs/core/include/workbench/runtime_layout.hpp
    libs/core/include/workbench/history_window.hpp
)
target_include_directories(workbench_core PUBLIC libs/core/include)
target_link_libraries(workbench_core PUBLIC Qt6::Core Qt6::Network Qt6::Sql)
if(WIN32)
    target_link_libraries(workbench_core PRIVATE Advapi32)
endif()

add_library(workbench_client libs/client/rpc_client.cpp libs/client/rpc_client.hpp)
target_include_directories(workbench_client PUBLIC libs/client)
target_link_libraries(workbench_client PUBLIC Qt6::Core Qt6::Network)

add_executable(workbenchd apps/backend/main.cpp apps/backend/rpc_service.cpp apps/backend/rpc_service.hpp
    apps/backend/rpc_server.cpp apps/backend/rpc_server.hpp
    apps/backend/background_job_manager.cpp apps/backend/background_job_manager.hpp)
target_link_libraries(workbenchd PRIVATE workbench_core)

add_library(workbench_tui_view
    apps/tui/cells.cpp apps/tui/cells.hpp
    apps/tui/mouse.cpp apps/tui/mouse.hpp
    apps/tui/selection.cpp apps/tui/selection.hpp
    apps/tui/transcript.cpp apps/tui/transcript.hpp
    apps/tui/screen.cpp apps/tui/screen.hpp)
target_include_directories(workbench_tui_view PUBLIC apps/tui)
target_link_libraries(workbench_tui_view PUBLIC Qt6::Core)

add_executable(workbench apps/cli/main.cpp apps/tui/fullscreen.cpp apps/tui/fullscreen.hpp
    apps/tui/terminal.cpp apps/tui/interaction.cpp)
target_link_libraries(workbench PRIVATE workbench_client workbench_tui_view)
if(WIN32)
    target_link_libraries(workbench PRIVATE User32)
endif()

add_executable(workbench-desktop apps/desktop/main.cpp apps/desktop/backend_client.cpp apps/desktop/backend_client.hpp
    apps/desktop/theme.cpp apps/desktop/theme.hpp
    apps/desktop/capability_dialog.cpp apps/desktop/capability_dialog.hpp
    apps/desktop/model_connection_dialog.cpp apps/desktop/model_connection_dialog.hpp
    apps/desktop/model_call_page.cpp apps/desktop/model_call_page.hpp
    apps/desktop/conversation_view.cpp apps/desktop/conversation_view.hpp
    apps/desktop/workbench_icons.hpp apps/desktop/chat_controls.hpp
    apps/desktop/workflow_designer.cpp apps/desktop/workflow_designer.hpp
    apps/desktop/workflow_canvas.cpp apps/desktop/workflow_canvas.hpp
    apps/desktop/mainwindow.cpp apps/desktop/mainwindow.hpp apps/desktop/workflow_editor.cpp apps/desktop/workflow_editor.hpp)
target_link_libraries(workbench-desktop PRIVATE workbench_client Qt6::Widgets)

add_executable(workbench-progress apps/progress/main.cpp apps/desktop/theme.cpp apps/desktop/theme.hpp)
target_link_libraries(workbench-progress PRIVATE workbench_client Qt6::Widgets)

include(CTest)
if(BUILD_TESTING)
    add_executable(workbench-tui-screen-test tests/tui_screen_test.cpp)
    target_link_libraries(workbench-tui-screen-test PRIVATE workbench_tui_view)
    add_test(NAME workbench-tui-screen COMMAND workbench-tui-screen-test)
    add_executable(workbench-tests tests/core_test.cpp)
    target_link_libraries(workbench-tests PRIVATE workbench_core)
    add_test(NAME workbench-core COMMAND workbench-tests)
    add_executable(workbench-model-attachments-test tests/model_attachments_test.cpp)
    target_link_libraries(workbench-model-attachments-test PRIVATE workbench_core)
    add_test(NAME workbench-model-attachments COMMAND workbench-model-attachments-test)
    add_executable(workbench-workspace-tools-test tests/workspace_tools_test.cpp)
    target_link_libraries(workbench-workspace-tools-test PRIVATE workbench_core)
    add_test(NAME workbench-workspace-tools COMMAND workbench-workspace-tools-test)
    add_executable(workbench-agent-test tests/agent_integration_test.cpp)
    target_link_libraries(workbench-agent-test PRIVATE workbench_core)
    add_test(NAME workbench-agent COMMAND workbench-agent-test)
    add_executable(workbench-agent-stream-test tests/agent_stream_test.cpp)
    target_link_libraries(workbench-agent-stream-test PRIVATE workbench_core)
    add_test(NAME workbench-agent-stream COMMAND workbench-agent-stream-test)
    add_executable(workbench-agent-interaction-test tests/agent_interaction_test.cpp)
    target_link_libraries(workbench-agent-interaction-test PRIVATE workbench_core)
    add_test(NAME workbench-agent-interaction COMMAND workbench-agent-interaction-test)
    add_executable(workbench-approval-turn-test tests/approval_turn_test.cpp)
    target_link_libraries(workbench-approval-turn-test PRIVATE workbench_core)
    add_test(NAME workbench-approval-turn COMMAND workbench-approval-turn-test)
    add_executable(workbench-model-stream-test tests/model_stream_test.cpp)
    target_link_libraries(workbench-model-stream-test PRIVATE workbench_core)
    add_test(NAME workbench-model-stream COMMAND workbench-model-stream-test)
    add_executable(workbench-ipc-test tests/ipc_test.cpp apps/desktop/backend_client.cpp apps/desktop/backend_client.hpp)
    target_link_libraries(workbench-ipc-test PRIVATE workbench_client)
    add_dependencies(workbench-ipc-test workbenchd)
    add_test(NAME workbench-ipc COMMAND workbench-ipc-test)
    add_executable(workbench-ipc-task-test tests/ipc_task_test.cpp apps/desktop/backend_client.cpp apps/desktop/backend_client.hpp)
    target_link_libraries(workbench-ipc-task-test PRIVATE workbench_client)
    add_dependencies(workbench-ipc-task-test workbenchd)
    add_test(NAME workbench-ipc-task COMMAND workbench-ipc-task-test)
    add_executable(workbench-cli-interrupt-test tests/cli_interrupt_test.cpp)
    target_link_libraries(workbench-cli-interrupt-test PRIVATE workbench_core)
    add_dependencies(workbench-cli-interrupt-test workbench workbenchd)
    add_test(NAME workbench-cli-interrupt COMMAND workbench-cli-interrupt-test)
    add_executable(workbench-workflow-store-test tests/workflow_store_test.cpp)
    target_link_libraries(workbench-workflow-store-test PRIVATE workbench_core)
    add_test(NAME workbench-workflow-store COMMAND workbench-workflow-store-test)
    add_executable(workbench-graph-test tests/workflow_graph_test.cpp)
    target_link_libraries(workbench-graph-test PRIVATE workbench_core)
    add_test(NAME workbench-graph COMMAND workbench-graph-test)
    add_executable(workbench-workflow-runtime-test tests/workflow_runtime_test.cpp)
    target_link_libraries(workbench-workflow-runtime-test PRIVATE workbench_core)
    add_test(NAME workbench-workflow-runtime COMMAND workbench-workflow-runtime-test)
    add_executable(workbench-capability-flow-test tests/capability_flow_test.cpp)
    target_link_libraries(workbench-capability-flow-test PRIVATE workbench_core)
    add_test(NAME workbench-capability-flow COMMAND workbench-capability-flow-test)
    add_executable(workbench-source-scenarios-test tests/source_scenarios_test.cpp)
    target_link_libraries(workbench-source-scenarios-test PRIVATE workbench_core)
    add_test(NAME workbench-source-scenarios COMMAND workbench-source-scenarios-test)
    add_executable(workbench-file-write-conflict-test tests/file_write_conflict_test.cpp)
    target_link_libraries(workbench-file-write-conflict-test PRIVATE workbench_core)
    add_test(NAME workbench-file-write-conflict COMMAND workbench-file-write-conflict-test)
    add_executable(workbench-workflow-desktop-test
        tests/workflow_desktop_test.cpp
        apps/desktop/backend_client.cpp apps/desktop/backend_client.hpp
        apps/desktop/theme.cpp apps/desktop/theme.hpp
        apps/desktop/capability_dialog.cpp apps/desktop/capability_dialog.hpp
        apps/desktop/model_connection_dialog.cpp apps/desktop/model_connection_dialog.hpp
        apps/desktop/model_call_page.cpp apps/desktop/model_call_page.hpp
        apps/desktop/conversation_view.cpp apps/desktop/conversation_view.hpp
        apps/desktop/workbench_icons.hpp apps/desktop/chat_controls.hpp
        apps/desktop/workflow_designer.cpp apps/desktop/workflow_designer.hpp
        apps/desktop/workflow_canvas.cpp apps/desktop/workflow_canvas.hpp
        apps/desktop/mainwindow.cpp apps/desktop/mainwindow.hpp
        apps/desktop/workflow_editor.cpp apps/desktop/workflow_editor.hpp)
    target_link_libraries(workbench-workflow-desktop-test PRIVATE workbench_client Qt6::Sql Qt6::Widgets)
    add_dependencies(workbench-workflow-desktop-test workbenchd workbench-progress)
    add_test(NAME workbench-workflow-desktop COMMAND workbench-workflow-desktop-test)
    add_executable(workbench-frontend-boundary-test
        tests/frontend_boundary_test.cpp
        apps/desktop/backend_client.cpp apps/desktop/backend_client.hpp)
    target_link_libraries(workbench-frontend-boundary-test PRIVATE workbench_client)
    add_dependencies(workbench-frontend-boundary-test workbench workbenchd)
    add_test(NAME workbench-frontend-boundary COMMAND workbench-frontend-boundary-test)
    add_executable(workbench-multitask-rpc-test tests/multitask_rpc_test.cpp)
    target_link_libraries(workbench-multitask-rpc-test PRIVATE workbench_client)
    add_dependencies(workbench-multitask-rpc-test workbenchd)
    add_test(NAME workbench-multitask-rpc COMMAND workbench-multitask-rpc-test)
    add_executable(workbench-runtime-layout-test tests/runtime_layout_test.cpp)
    target_link_libraries(workbench-runtime-layout-test PRIVATE workbench_core)
    add_test(NAME workbench-runtime-layout COMMAND workbench-runtime-layout-test)
    add_executable(workbench-background-job-test tests/background_job_test.cpp
        apps/backend/background_job_manager.cpp apps/backend/background_job_manager.hpp)
    target_link_libraries(workbench-background-job-test PRIVATE Qt6::Core)
    add_test(NAME workbench-background-job COMMAND workbench-background-job-test)
    add_executable(workbench-background-tool-test tests/background_tool_test.cpp)
    target_link_libraries(workbench-background-tool-test PRIVATE workbench_core)
    add_test(NAME workbench-background-tool COMMAND workbench-background-tool-test)
    add_executable(workbench-background-rpc-test tests/background_rpc_test.cpp)
    target_link_libraries(workbench-background-rpc-test PRIVATE workbench_client)
    add_dependencies(workbench-background-rpc-test workbenchd)
    add_test(NAME workbench-background-rpc COMMAND workbench-background-rpc-test)
    add_executable(workbench-model-call-budget-test tests/model_call_budget_test.cpp)
    target_link_libraries(workbench-model-call-budget-test PRIVATE workbench_core)
    add_test(NAME workbench-model-call-budget COMMAND workbench-model-call-budget-test)
    add_executable(workbench-history-window-test tests/history_window_test.cpp)
    target_link_libraries(workbench-history-window-test PRIVATE workbench_core)
    add_test(NAME workbench-history-window COMMAND workbench-history-window-test)
    add_executable(workbench-model-budget-rpc-test tests/model_budget_rpc_test.cpp)
    target_link_libraries(workbench-model-budget-rpc-test PRIVATE workbench_client)
    add_dependencies(workbench-model-budget-rpc-test workbenchd)
    add_test(NAME workbench-model-budget-rpc COMMAND workbench-model-budget-rpc-test)
    add_executable(workbench-approval-policy-rpc-test tests/approval_policy_rpc_test.cpp)
    target_link_libraries(workbench-approval-policy-rpc-test PRIVATE workbench_client Qt6::Sql)
    add_dependencies(workbench-approval-policy-rpc-test workbenchd)
    add_test(NAME workbench-approval-policy-rpc COMMAND workbench-approval-policy-rpc-test)
    add_executable(workbench-approval-policy-test tests/approval_policy_test.cpp)
    target_link_libraries(workbench-approval-policy-test PRIVATE workbench_core)
    add_test(NAME workbench-approval-policy COMMAND workbench-approval-policy-test)
endif()

install(TARGETS workbenchd workbench workbench-desktop workbench-progress RUNTIME DESTINATION bin)
