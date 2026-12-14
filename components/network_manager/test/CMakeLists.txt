# return_route_requests.cpp is compiled directly, instead of linking
# network_manager, so that the test replaces Network Management and the Z-Wave
# attribute store helpers with fakes.
add_zpc_gtest(
  NAME test_return_route_requests
  SRCS test_return_route_requests.cpp
       ../src/return_route_requests.cpp
       ../../attribute_store/src/zpc_attribute_store_type_registration.cpp
  LIBS zpc_attribute_store_core component_connector command_class_wake_up_interface zwave_definitions
  INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/../include
           ${CMAKE_CURRENT_SOURCE_DIR}/../../attribute_store/src
           ${CMAKE_CURRENT_SOURCE_DIR}/../../network_monitor/include
           ${CMAKE_CURRENT_SOURCE_DIR}/../../network_monitor/include/generated
           $<TARGET_PROPERTY:zpc_attribute_store,INTERFACE_INCLUDE_DIRECTORIES>
           $<TARGET_PROPERTY:zwave_controller,INTERFACE_INCLUDE_DIRECTORIES>
           $<TARGET_PROPERTY:zwave_network_management,INTERFACE_INCLUDE_DIRECTORIES>)

add_zpc_gtest(
  NAME test_priority_return_route_records
  SRCS test_priority_return_route_records.cpp
       ../src/priority_return_route_records.cpp
       ../../attribute_store/src/zpc_attribute_store_type_registration.cpp
  LIBS zpc_attribute_store_core zwave_definitions
  INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/../include
           ${CMAKE_CURRENT_SOURCE_DIR}/../../attribute_store/src
           $<TARGET_PROPERTY:zpc_attribute_store,INTERFACE_INCLUDE_DIRECTORIES>
           $<TARGET_PROPERTY:zwave_controller,INTERFACE_INCLUDE_DIRECTORIES>
           $<TARGET_PROPERTY:zwave_network_management,INTERFACE_INCLUDE_DIRECTORIES>)

# priority_routing.cpp is compiled directly, so that the test replaces the
# Serial API, Network Management and the layers below the commands with fakes.
add_zpc_gtest(
  NAME test_priority_routing
  SRCS test_priority_routing.cpp
       ../src/priority_routing.cpp
  LIBS utils zwave_definitions nlohmann_json::nlohmann_json
  INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/../include
           $<TARGET_PROPERTY:zpc_attribute_store,INTERFACE_INCLUDE_DIRECTORIES>
           $<TARGET_PROPERTY:zwave_api,INTERFACE_INCLUDE_DIRECTORIES>
           $<TARGET_PROPERTY:zwave_controller,INTERFACE_INCLUDE_DIRECTORIES>
           $<TARGET_PROPERTY:zwave_network_management,INTERFACE_INCLUDE_DIRECTORIES>)
