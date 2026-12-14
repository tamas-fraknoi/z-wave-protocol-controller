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

/**
 * @defgroup priority_routing Priority routing commands
 * @ingroup ucl_mqtt
 * @brief What the priority routing MQTT commands do, without the MQTT.
 *
 * Every function takes the payload of a command, validates it, does the work
 * and returns the JSON of the report to publish. Publishing, and picking the
 * topic, is up to the caller.
 *
 * The controller priority route commands finish at once. The return route
 * commands that change the end device finish later: they return a report
 * only when the request is refused, and the report of an accepted request
 * comes from @ref return_route_completion_report or
 * @ref return_route_failure_report.
 *
 * @{
 */

#ifndef PRIORITY_ROUTING_HPP
#define PRIORITY_ROUTING_HPP

#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "return_route_requests.hpp"
#include "sl_status.h"
#include "zwave_network_management_types.h"

namespace zwave_component::priority_routing
{
    /// Sets the application priority route of the controller towards a node, and reads it back.
    nlohmann::json set_route(const std::string &message);

    /// Reports the best route the controller holds towards a node.
    nlohmann::json get_route(const std::string &message);

    /// Releases the application priority route of the controller towards a node.
    nlohmann::json clear_route(const std::string &message);

    /**
     * @brief Assigns a priority return route to an end device.
     * @returns The failure report if the request is refused, nothing if it is accepted.
     */
    std::optional<nlohmann::json> set_return_route(const std::string &message);

    /**
     * @brief Deletes the return routes of an end device, except the one to the SUC.
     * @returns The failure report if the request is refused, nothing if it is accepted.
     */
    std::optional<nlohmann::json> delete_return_routes(const std::string &message);

    /**
     * @brief Deletes the return route of an end device to the SUC.
     * @returns The failure report if the request is refused, nothing if it is accepted.
     */
    std::optional<nlohmann::json> delete_suc_return_route(const std::string &message);

    /// Reports the priority return routes ZPC assigned to an end device, from ZPC's own record.
    nlohmann::json get_return_route(const std::string &message);

    /// The report of an accepted return route request that Network Management finished.
    nlohmann::json return_route_completion_report(const zwave_network_management_return_route_request_t &request, sl_status_t status);

    /// The report of a held return route request that was given up on.
    nlohmann::json return_route_failure_report(const zwave_network_management_return_route_request_t &request, return_route_request_failure_t failure);
}  // namespace zwave_component::priority_routing

#endif  // PRIORITY_ROUTING_HPP
/** @} end priority_routing */
