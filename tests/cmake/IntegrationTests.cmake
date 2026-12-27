gamehq_add_test(tst_integrationprotocol
    tst_integrationprotocol.cpp
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationProtocol.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalPeer.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalIntegrationServer.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalIntegrationServer.h")
target_link_libraries(tst_integrationprotocol PRIVATE Qt6::Network)

gamehq_add_test(tst_integrationservice
    tst_integrationservice.cpp
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationProtocol.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalPeer.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalIntegrationServer.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalIntegrationServer.h"
    "${CMAKE_SOURCE_DIR}/src/integration/ExternalGameContext.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/ExternalGameContext.h"
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationService.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationService.h")
target_link_libraries(tst_integrationservice PRIVATE Qt6::Network)

# t42/A12: both local IPC endpoints under bursts, stalls and malformed input.
gamehq_add_test(tst_ipcbounds
    tst_ipcbounds.cpp
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationProtocol.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalPeer.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalIntegrationServer.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalIntegrationServer.h")
target_link_libraries(tst_ipcbounds PRIVATE Qt6::Network psapi)

add_executable(integration_server_fixture
    integration_server_fixture.cpp
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationProtocol.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalPeer.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalIntegrationServer.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalIntegrationServer.h"
    "${CMAKE_SOURCE_DIR}/src/integration/ExternalGameContext.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/ExternalGameContext.h"
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationService.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationService.h")
target_include_directories(integration_server_fixture PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(integration_server_fixture PRIVATE Qt6::Core Qt6::Network)
set_target_properties(integration_server_fixture PROPERTIES WIN32_EXECUTABLE FALSE)
gamehq_enable_warnings(integration_server_fixture)

gamehq_add_test(tst_integrationclient
    tst_integrationclient.cpp
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationProtocol.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationClient.cpp")
target_link_libraries(tst_integrationclient PRIVATE Qt6::Network)
target_compile_definitions(tst_integrationclient PRIVATE
    INTEGRATION_SERVER_FIXTURE="$<TARGET_FILE:integration_server_fixture>")
add_dependencies(tst_integrationclient integration_server_fixture)

set_tests_properties(tst_integrationservice tst_integrationclient PROPERTIES TIMEOUT 300)
