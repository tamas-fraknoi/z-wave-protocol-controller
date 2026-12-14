/******************************************************************************
 * # License
 * <b>Copyright 2026 Silicon Laboratories Inc. www.silabs.com</b>
 ******************************************************************************
 * The licensor of this software is Silicon Laboratories Inc. Your use of this
 * software is governed by the terms of Silicon Labs Master Software License
 * Agreement (MSLA) available at
 * www.silabs.com/about-us/legal/master-software-license-agreement. This
 * software is distributed to you in Source Code format and is governed by the
 * sections of the MSLA applicable to Source Code.
 *
 *****************************************************************************/

#include "return_route_requests.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include "attribute_store_defined_attribute_types.h"
#include "attribute_store_helper.h"
#include "command_class_wake_up_events.hpp"
#include "command_class_wake_up_types.hpp"
#include "component_connector.hpp"
#include "log.h"
#include "network_monitor_attribute_store.hpp"
#include "network_monitor_network_status.h"
#include "zpc_attribute_store_network_helper.h"
#include "zwave_network_management.h"
#include "zwave_utils.h"

using namespace zwave_command_class::command_class_wake_up_types;

namespace zwave_component
{
    namespace
    {
        constexpr const char *LOG_TAG = "return_route_requests";

        // Layout of a held request, which is the value of its attribute:
        //   operation (1 byte), destination node ID (2 bytes, native order), priority route (5 bytes).
        // The source node ID is the NodeID the attribute sits under.
        constexpr size_t OPERATION_OFFSET   = 0;
        constexpr size_t OPERATION_SIZE     = sizeof(uint8_t);
        constexpr size_t DESTINATION_OFFSET = OPERATION_OFFSET + OPERATION_SIZE;
        constexpr size_t DESTINATION_SIZE   = sizeof(uint16_t);
        constexpr size_t ROUTE_OFFSET       = DESTINATION_OFFSET + DESTINATION_SIZE;
        constexpr size_t ROUTE_SIZE         = ZWAVE_NETWORK_MANAGEMENT_PRIORITY_ROUTE_SIZE;
        constexpr size_t HELD_REQUEST_SIZE  = ROUTE_OFFSET + ROUTE_SIZE;

        using held_request_bytes_t = std::array<uint8_t, HELD_REQUEST_SIZE>;
        using request_t            = zwave_network_management_return_route_request_t;

        // Guards the held requests, so that a request is released or given up on only once.
        std::mutex held_requests_mutex;

        // Guards the failure handler.
        std::mutex failure_handler_mutex;
        return_route_request_failure_handler_t failure_handler;

        // Set while this module deletes a held attribute, to tell it apart from the
        // deletion of the attribute when its node is removed. Attribute store
        // callbacks run on the thread that deletes.
        thread_local bool removing_held_request = false;

        held_request_bytes_t encode(const request_t &request)
        {
            held_request_bytes_t bytes = {};
            bytes[OPERATION_OFFSET]    = static_cast<uint8_t>(request.operation);
            std::memcpy(&bytes[DESTINATION_OFFSET], &request.destination_node_id, DESTINATION_SIZE);
            std::memcpy(&bytes[ROUTE_OFFSET], request.priority_route, ROUTE_SIZE);
            return bytes;
        }

        // Reads a held request. Returns nothing if the value is not a valid request.
        std::optional<request_t> read_held_request(attribute_store_node_t held_node)
        {
            held_request_bytes_t bytes = {};
            if (SL_STATUS_OK != attribute_store_get_reported(held_node, bytes.data(), bytes.size())) {
                return std::nullopt;
            }
            if (bytes[OPERATION_OFFSET] > static_cast<uint8_t>(ZWAVE_NETWORK_MANAGEMENT_RETURN_ROUTE_DELETE_SUC)) {
                return std::nullopt;
            }

            request_t request = {};
            request.operation = static_cast<zwave_network_management_return_route_operation_t>(bytes[OPERATION_OFFSET]);
            std::memcpy(&request.destination_node_id, &bytes[DESTINATION_OFFSET], DESTINATION_SIZE);
            std::memcpy(request.priority_route, &bytes[ROUTE_OFFSET], ROUTE_SIZE);

            attribute_store_node_t node_id_node = attribute_store_get_first_parent_with_type(held_node, ATTRIBUTE_NODE_ID);
            zwave_node_id_t node_id             = 0;
            if (SL_STATUS_OK != attribute_store_get_reported(node_id_node, &node_id, sizeof(node_id))) {
                return std::nullopt;
            }
            request.node_id = node_id;
            return request;
        }

        void notify_failure(const request_t &request, return_route_request_failure_t failure)
        {
            return_route_request_failure_handler_t handler;
            {
                std::lock_guard<std::mutex> lock(failure_handler_mutex);
                handler = failure_handler;
            }
            sl_log_info(LOG_TAG, "Held return route request for NodeID %d given up on, reason %d", request.node_id, static_cast<int>(failure));
            if (handler) {
                handler(request, failure);
            }
        }

        // Finds the request held for a node, operation and destination, or an invalid node.
        attribute_store_node_t find_held_node(attribute_store_node_t node_id_node, const request_t &request)
        {
            const size_t held_count = attribute_store_get_node_child_count_by_type(node_id_node, ATTRIBUTE_PENDING_RETURN_ROUTE_REQUEST);
            for (size_t i = 0; i < held_count; i++) {
                attribute_store_node_t held_node = attribute_store_get_node_child_by_type(node_id_node, ATTRIBUTE_PENDING_RETURN_ROUTE_REQUEST, static_cast<uint32_t>(i));
                const auto held                  = read_held_request(held_node);
                if (held && held->operation == request.operation && held->destination_node_id == request.destination_node_id) {
                    return held_node;
                }
            }
            return ATTRIBUTE_STORE_INVALID_NODE;
        }

        // Holds a request. A request held for the same node, operation and destination is replaced and returned.
        // The new request goes after the other held requests, as they run in the order they were made.
        std::optional<request_t> hold(attribute_store_node_t node_id_node, const request_t &request, sl_status_t &status)
        {
            std::lock_guard<std::mutex> lock(held_requests_mutex);
            const held_request_bytes_t bytes = encode(request);

            const attribute_store_node_t replaced_node = find_held_node(node_id_node, request);
            std::optional<request_t> replaced;
            if (replaced_node != ATTRIBUTE_STORE_INVALID_NODE) {
                replaced              = read_held_request(replaced_node);
                removing_held_request = true;
                attribute_store_delete_node(replaced_node);
                removing_held_request = false;
            }
            const attribute_store_node_t held_node = attribute_store_add_node(ATTRIBUTE_PENDING_RETURN_ROUTE_REQUEST, node_id_node);
            status                                 = attribute_store_set_reported(held_node, bytes.data(), bytes.size());
            return replaced;
        }

        // Removes the held requests of a node from the attribute store and returns them, oldest first.
        std::vector<request_t> take_held_requests(attribute_store_node_t node_id_node)
        {
            std::lock_guard<std::mutex> lock(held_requests_mutex);
            std::vector<request_t> taken;

            std::vector<attribute_store_node_t> held_nodes;
            const size_t held_count = attribute_store_get_node_child_count_by_type(node_id_node, ATTRIBUTE_PENDING_RETURN_ROUTE_REQUEST);
            for (size_t i = 0; i < held_count; i++) {
                held_nodes.push_back(attribute_store_get_node_child_by_type(node_id_node, ATTRIBUTE_PENDING_RETURN_ROUTE_REQUEST, static_cast<uint32_t>(i)));
            }

            for (attribute_store_node_t held_node: held_nodes) {
                if (const auto held = read_held_request(held_node)) {
                    taken.push_back(*held);
                }
                removing_held_request = true;
                attribute_store_delete_node(held_node);
                removing_held_request = false;
            }
            return taken;
        }

        // A held attribute was deleted by something else than this module: its node is gone.
        void on_held_request_changed(attribute_store_node_t held_node, attribute_store_change_t change)
        {
            if (change != ATTRIBUTE_DELETED || removing_held_request) {
                return;
            }
            if (const auto held = read_held_request(held_node)) {
                notify_failure(*held, return_route_request_failure_t::node_removed);
            }
        }

        // The network monitor gave up on a node that did not wake up.
        void on_network_status_changed(attribute_store_node_t network_status_node, attribute_store_change_t change)
        {
            if (change != ATTRIBUTE_UPDATED) {
                return;
            }
            NetworkMonitorNetworkStatus status = NETWORK_MONITOR_NETWORK_STATUS_ONLINE_FUNCTIONAL;
            if (SL_STATUS_OK != attribute_store_get_reported(network_status_node, &status, sizeof(status)) || status != NETWORK_MONITOR_NETWORK_STATUS_OFFLINE) {
                return;
            }
            return_route_requests_fail(attribute_store_get_first_parent_with_type(network_status_node, ATTRIBUTE_NODE_ID), return_route_request_failure_t::timeout);
        }

        sl_status_t on_wake_up_notification(const wake_up_notification_payload_t &payload)
        {
            return_route_requests_release(attribute_store_get_first_parent_with_type(payload.device_endpoint_node, ATTRIBUTE_NODE_ID));
            return SL_STATUS_OK;
        }
    }  // namespace

    sl_status_t return_route_requests_init(return_route_request_failure_handler_t handler)
    {
        {
            std::lock_guard<std::mutex> lock(failure_handler_mutex);
            failure_handler = std::move(handler);
        }

        sl_status_t status = attribute_store_register_callback_by_type(&on_held_request_changed, ATTRIBUTE_PENDING_RETURN_ROUTE_REQUEST);
        if (status != SL_STATUS_OK) {
            return status;
        }
        status = attribute_store_register_callback_by_type_and_state(&on_network_status_changed, network_monitor::network_monitor_attributes_t::network_status, REPORTED_ATTRIBUTE);
        if (status != SL_STATUS_OK) {
            return status;
        }

        component_connector connector;
        return connector.connect_typed<command_class_wake_up_events_t, wake_up_notification_payload_t>(command_class_wake_up_events_t::COMMAND_CLASS_WAKE_UP_NOTIFICATION_RECEIVED, &on_wake_up_notification);
    }

    sl_status_t return_route_requests_submit(const zwave_network_management_return_route_request_t &request)
    {
        const attribute_store_node_t node_id_node = attribute_store_network_helper_get_zwave_node_id_node(request.node_id);
        if (node_id_node == ATTRIBUTE_STORE_INVALID_NODE) {
            return SL_STATUS_NOT_FOUND;
        }

        if (zwave_get_operating_mode(request.node_id) != OPERATING_MODE_NL) {
            return zwave_network_management_request_return_route(&request);
        }

        sl_status_t status                      = SL_STATUS_OK;
        const std::optional<request_t> replaced = hold(node_id_node, request, status);
        if (replaced) {
            notify_failure(*replaced, return_route_request_failure_t::superseded);
        }
        return status;
    }

    void return_route_requests_release(attribute_store_node_t node_id_node)
    {
        if (node_id_node == ATTRIBUTE_STORE_INVALID_NODE) {
            return;
        }
        for (const request_t &request: take_held_requests(node_id_node)) {
            const sl_status_t status = zwave_network_management_request_return_route(&request);
            if (status == SL_STATUS_BUSY) {
                notify_failure(request, return_route_request_failure_t::busy);
            } else if (status != SL_STATUS_OK) {
                notify_failure(request, return_route_request_failure_t::operation_failed);
            }
        }
    }

    void return_route_requests_fail(attribute_store_node_t node_id_node, return_route_request_failure_t failure)
    {
        if (node_id_node == ATTRIBUTE_STORE_INVALID_NODE) {
            return;
        }
        for (const request_t &request: take_held_requests(node_id_node)) {
            notify_failure(request, failure);
        }
    }
}  // namespace zwave_component
