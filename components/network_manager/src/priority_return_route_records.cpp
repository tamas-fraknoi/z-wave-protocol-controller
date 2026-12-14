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

#include "priority_return_route_records.hpp"

#include <array>
#include <cstring>
#include <mutex>
#include <optional>

#include "attribute_store_defined_attribute_types.h"
#include "attribute_store_helper.h"
#include "log.h"
#include "zpc_attribute_store_network_helper.h"
#include "zwave_controller_callbacks.h"
#include "zwave_network_management.h"

namespace zwave_component
{
    namespace
    {
        constexpr const char *LOG_TAG = "priority_return_route_records";

        // Layout of a record, which is the value of its attribute:
        //   destination node ID (2 bytes, native order), priority route (5 bytes).
        // The source node ID is the NodeID the attribute sits under.
        constexpr size_t DESTINATION_OFFSET = 0;
        constexpr size_t DESTINATION_SIZE   = sizeof(uint16_t);
        constexpr size_t ROUTE_OFFSET       = DESTINATION_OFFSET + DESTINATION_SIZE;
        constexpr size_t ROUTE_SIZE         = ZWAVE_NETWORK_MANAGEMENT_PRIORITY_ROUTE_SIZE;
        constexpr size_t RECORD_SIZE        = ROUTE_OFFSET + ROUTE_SIZE;

        using record_bytes_t = std::array<uint8_t, RECORD_SIZE>;

        // Records are changed from the Z-Wave callbacks and read by the MQTT API.
        std::mutex records_mutex;

        std::optional<priority_return_route_record_t> read_record(attribute_store_node_t record_node)
        {
            record_bytes_t bytes = {};
            if (SL_STATUS_OK != attribute_store_get_reported(record_node, bytes.data(), bytes.size())) {
                return std::nullopt;
            }
            priority_return_route_record_t record = {};
            std::memcpy(&record.destination_node_id, &bytes[DESTINATION_OFFSET], DESTINATION_SIZE);
            std::memcpy(record.priority_route, &bytes[ROUTE_OFFSET], ROUTE_SIZE);
            return record;
        }

        // Deletes the records of a node for which the predicate holds. A value that
        // is not a record, for example from a damaged database, is always deleted.
        template<typename Predicate> void remove_records(zwave_node_id_t node_id, Predicate should_remove)
        {
            const attribute_store_node_t node_id_node = attribute_store_network_helper_get_zwave_node_id_node(node_id);
            if (node_id_node == ATTRIBUTE_STORE_INVALID_NODE) {
                return;
            }

            std::lock_guard<std::mutex> lock(records_mutex);
            // Walk backwards: deleting a record shifts the ones after it.
            for (size_t i = attribute_store_get_node_child_count_by_type(node_id_node, ATTRIBUTE_PRIORITY_RETURN_ROUTE_RECORD); i > 0; i--) {
                const attribute_store_node_t record_node = attribute_store_get_node_child_by_type(node_id_node, ATTRIBUTE_PRIORITY_RETURN_ROUTE_RECORD, static_cast<uint32_t>(i - 1));
                const auto record                        = read_record(record_node);
                if (!record || should_remove(*record)) {
                    attribute_store_delete_node(record_node);
                }
            }
        }

        void remove_all_records(zwave_node_id_t node_id)
        {
            remove_records(node_id, [](const priority_return_route_record_t &) { return true; });
        }

        void store_record(zwave_node_id_t node_id, const zwave_network_management_return_route_request_t &request)
        {
            const attribute_store_node_t node_id_node = attribute_store_network_helper_get_zwave_node_id_node(node_id);
            if (node_id_node == ATTRIBUTE_STORE_INVALID_NODE) {
                return;
            }

            record_bytes_t bytes = {};
            std::memcpy(&bytes[DESTINATION_OFFSET], &request.destination_node_id, DESTINATION_SIZE);
            std::memcpy(&bytes[ROUTE_OFFSET], request.priority_route, ROUTE_SIZE);

            std::lock_guard<std::mutex> lock(records_mutex);
            const attribute_store_node_t record_node = attribute_store_add_node(ATTRIBUTE_PRIORITY_RETURN_ROUTE_RECORD, node_id_node);
            if (SL_STATUS_OK != attribute_store_set_reported(record_node, bytes.data(), bytes.size())) {
                sl_log_warning(LOG_TAG, "Could not store the priority return route of NodeID %d", node_id);
            }
        }

        void on_return_route_request_completed(const zwave_network_management_return_route_request_t *request, sl_status_t status)
        {
            const zwave_node_id_t node_id = request->node_id;
            switch (request->operation) {
                case ZWAVE_NETWORK_MANAGEMENT_RETURN_ROUTE_ASSIGN_PRIORITY: {
                    // Whatever the outcome, the route to this destination is not what was recorded before.
                    const zwave_node_id_t destination = request->destination_node_id;
                    remove_records(node_id, [destination](const priority_return_route_record_t &record) { return record.destination_node_id == destination; });
                    if (status == SL_STATUS_OK) {
                        store_record(node_id, *request);
                    }
                    break;
                }
                case ZWAVE_NETWORK_MANAGEMENT_RETURN_ROUTE_DELETE: {
                    // Deletes every return route except the one to the SUC, which ZPC is.
                    if (status == SL_STATUS_OK) {
                        const zwave_node_id_t suc_node_id = zwave_network_management_get_node_id();
                        remove_records(node_id, [suc_node_id](const priority_return_route_record_t &record) { return record.destination_node_id != suc_node_id; });
                    }
                    break;
                }
                case ZWAVE_NETWORK_MANAGEMENT_RETURN_ROUTE_DELETE_SUC: {
                    if (status == SL_STATUS_OK) {
                        const zwave_node_id_t suc_node_id = zwave_network_management_get_node_id();
                        remove_records(node_id, [suc_node_id](const priority_return_route_record_t &record) { return record.destination_node_id == suc_node_id; });
                    }
                    break;
                }
            }
        }

        void on_return_routes_changed_by_zpc(zwave_node_id_t node_id)
        {
            remove_all_records(node_id);
        }

        void on_node_id_assigned(zwave_node_id_t node_id, bool, zwave_protocol_t)
        {
            remove_all_records(node_id);
        }

        void on_node_deleted(zwave_node_id_t node_id)
        {
            remove_all_records(node_id);
        }

        const zwave_controller_callbacks_t callbacks = {
          .on_node_id_assigned               = &on_node_id_assigned,
          .on_node_deleted                   = &on_node_deleted,
          .on_return_route_request_completed = &on_return_route_request_completed,
          .on_return_routes_changed_by_zpc   = &on_return_routes_changed_by_zpc,
        };
    }  // namespace

    sl_status_t priority_return_route_records_init()
    {
        return zwave_controller_register_callbacks(&callbacks);
    }

    std::vector<priority_return_route_record_t> priority_return_route_records_get(zwave_node_id_t node_id)
    {
        std::vector<priority_return_route_record_t> records;
        const attribute_store_node_t node_id_node = attribute_store_network_helper_get_zwave_node_id_node(node_id);
        if (node_id_node == ATTRIBUTE_STORE_INVALID_NODE) {
            return records;
        }

        std::lock_guard<std::mutex> lock(records_mutex);
        const size_t record_count = attribute_store_get_node_child_count_by_type(node_id_node, ATTRIBUTE_PRIORITY_RETURN_ROUTE_RECORD);
        for (size_t i = 0; i < record_count; i++) {
            const attribute_store_node_t record_node = attribute_store_get_node_child_by_type(node_id_node, ATTRIBUTE_PRIORITY_RETURN_ROUTE_RECORD, static_cast<uint32_t>(i));
            if (const auto record = read_record(record_node)) {
                records.push_back(*record);
            }
        }
        return records;
    }
}  // namespace zwave_component
