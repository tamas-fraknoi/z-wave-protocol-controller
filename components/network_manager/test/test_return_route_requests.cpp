/******************************************************************************
 * # License
 * <b>Copyright 2026 Silicon Laboratories Inc. www.silabs.com</b>
 ******************************************************************************
 * The licensor of this software is Silicon Laboratories Inc. Your use of this
 * software is governed by the terms of the Silicon Labs Master Software License
 * Agreement (MSLA) available at
 * www.silabs.com/about-us/legal/master-software-license-agreement. This
 * software is distributed to you in Source Code format and governed by the
 * sections of the MSLA applicable to Source Code.
 *
 ******************************************************************************/

// Return route requests (priority assign and delete) that are submitted to
// Network Management, or held in the attribute store for sleeping nodes.

#include <gtest/gtest.h>

#include <cstring>
#include <map>
#include <utility>
#include <vector>

#include "attribute.hpp"
#include "attribute_store.h"
#include "attribute_store_defined_attribute_types.h"
#include "attribute_store_fixt.h"
#include "attribute_store_helper.h"
#include "command_class_wake_up_events.hpp"
#include "command_class_wake_up_types.hpp"
#include "component_connector.hpp"
#include "network_monitor_attribute_store.hpp"
#include "network_monitor_network_status.h"
#include "return_route_requests.hpp"
#include "zpc_attribute_store_type_registration.h"
#include "zwave_network_management.h"
#include "zwave_utils.h"

using namespace zwave_component;
using namespace zwave_command_class::command_class_wake_up_types;
using request_t = zwave_network_management_return_route_request_t;

namespace
{
    constexpr zwave_home_id_t TEST_HOME_ID = 0x12345678;
    constexpr zwave_node_id_t ZPC_NODE_ID  = 1;

    // One node of each operating mode, and a node that is not in the network.
    constexpr zwave_node_id_t SLEEPING_NODE_ID       = 5;
    constexpr zwave_node_id_t OTHER_SLEEPING_NODE_ID = 6;
    constexpr zwave_node_id_t LISTENING_NODE_ID      = 7;
    constexpr zwave_node_id_t FLIRS_NODE_ID          = 8;
    constexpr zwave_node_id_t UNKNOWN_NODE_ID        = 99;

    // Two different routes: repeaters 2 and 3 at 40k, and repeater 4 at 100k.
    // Four repeaters (0 means unused) followed by the speed.
    constexpr uint16_t ROUTE_SPEED_40K  = 0x02;
    constexpr uint16_t ROUTE_SPEED_100K = 0x03;

    // Size of a value that is too short to be a held request.
    constexpr size_t TRUNCATED_VALUE_SIZE = 3;

    // The operating mode of every node of the test network.
    std::map<zwave_node_id_t, zwave_operating_mode_t> operating_modes;

    std::vector<request_t> submitted_to_network_management;
    sl_status_t network_management_status = SL_STATUS_OK;

    struct Failure {
            request_t request;
            return_route_request_failure_t failure;
    };
    std::vector<Failure> failures;

    request_t request_for(zwave_network_management_return_route_operation_t operation, zwave_node_id_t node_id, zwave_node_id_t destination, uint8_t first_repeater, uint16_t speed)
    {
        request_t request                                                        = {};
        request.operation                                                        = operation;
        request.node_id                                                          = node_id;
        request.destination_node_id                                              = destination;
        request.priority_route[0]                                                = first_repeater;
        request.priority_route[ZWAVE_NETWORK_MANAGEMENT_PRIORITY_ROUTE_SIZE - 1] = static_cast<uint8_t>(speed);
        return request;
    }

    request_t priority_assign(zwave_node_id_t node_id, uint8_t first_repeater = 2, uint16_t speed = ROUTE_SPEED_40K)
    {
        return request_for(ZWAVE_NETWORK_MANAGEMENT_RETURN_ROUTE_ASSIGN_PRIORITY, node_id, ZPC_NODE_ID, first_repeater, speed);
    }

    request_t delete_all(zwave_node_id_t node_id)
    {
        return request_for(ZWAVE_NETWORK_MANAGEMENT_RETURN_ROUTE_DELETE, node_id, 0, 0, 0);
    }

    request_t delete_suc(zwave_node_id_t node_id)
    {
        return request_for(ZWAVE_NETWORK_MANAGEMENT_RETURN_ROUTE_DELETE_SUC, node_id, 0, 0, 0);
    }

    bool same(const request_t &a, const request_t &b)
    {
        return a.operation == b.operation && a.node_id == b.node_id && a.destination_node_id == b.destination_node_id && std::memcmp(a.priority_route, b.priority_route, sizeof(a.priority_route)) == 0;
    }
}  // namespace

extern "C" {
attribute_store_node_t attribute_store_network_helper_get_zwave_node_id_node(zwave_node_id_t node_id)
{
    const zwave_home_id_t home_id = TEST_HOME_ID;
    attribute_store_node_t home   = attribute_store_get_node_child_by_value(attribute_store_get_root(), ATTRIBUTE_HOME_ID, REPORTED_ATTRIBUTE, reinterpret_cast<const uint8_t *>(&home_id), sizeof(home_id), 0);
    return attribute_store_get_node_child_by_value(home, ATTRIBUTE_NODE_ID, REPORTED_ATTRIBUTE, reinterpret_cast<const uint8_t *>(&node_id), sizeof(node_id), 0);
}

zwave_operating_mode_t zwave_get_operating_mode(zwave_node_id_t node_id)
{
    return operating_modes.at(node_id);
}

sl_status_t zwave_network_management_request_return_route(const zwave_network_management_return_route_request_t *request)
{
    submitted_to_network_management.push_back(*request);
    return network_management_status;
}
}

class ReturnRouteRequestsTest : public ::testing::Test
{
    protected:
        void SetUp() override
        {
            submitted_to_network_management.clear();
            failures.clear();
            operating_modes.clear();
            network_management_status = SL_STATUS_OK;

            ASSERT_EQ(SL_STATUS_OK, attribute_store_init());
            ASSERT_EQ(SL_STATUS_OK, zpc_attribute_store_register_known_attribute_types());
            home_node = attribute_store::attribute::root().emplace_node(ATTRIBUTE_HOME_ID, TEST_HOME_ID);

            // Nodes of every operating mode, each with the network status the network monitor keeps.
            add_node(SLEEPING_NODE_ID, OPERATING_MODE_NL);
            add_node(OTHER_SLEEPING_NODE_ID, OPERATING_MODE_NL);
            add_node(LISTENING_NODE_ID, OPERATING_MODE_AL);
            add_node(FLIRS_NODE_ID, OPERATING_MODE_FL);

            ASSERT_EQ(SL_STATUS_OK, return_route_requests_init(record_failure));
        }

        void TearDown() override
        {
            attribute_store_teardown();
        }

        static void record_failure(const request_t &request, return_route_request_failure_t failure)
        {
            failures.push_back({request, failure});
        }

        void add_node(zwave_node_id_t node_id, zwave_operating_mode_t operating_mode)
        {
            operating_modes[node_id] = operating_mode;
            auto node                = home_node.emplace_node(ATTRIBUTE_NODE_ID, node_id);
            // The network monitor keeps the status in a group under the NodeID.
            auto group = node.emplace_node(network_monitor::network_monitor_attributes_t::NETWORK_MONITOR_GROUP);
            group.emplace_node(network_monitor::network_monitor_attributes_t::network_status, static_cast<NetworkMonitorNetworkStatus>(NETWORK_MONITOR_NETWORK_STATUS_ONLINE_FUNCTIONAL));
        }

        attribute_store_node_t node_id_node(zwave_node_id_t node_id)
        {
            return attribute_store_get_node_child_by_value(home_node, ATTRIBUTE_NODE_ID, REPORTED_ATTRIBUTE, reinterpret_cast<const uint8_t *>(&node_id), sizeof(node_id), 0);
        }

        size_t held_count(zwave_node_id_t node_id)
        {
            return attribute_store_get_node_child_count_by_type(node_id_node(node_id), ATTRIBUTE_PENDING_RETURN_ROUTE_REQUEST);
        }

        void set_network_status(zwave_node_id_t node_id, NetworkMonitorNetworkStatus status)
        {
            attribute_store_node_t group = attribute_store_get_node_child_by_type(node_id_node(node_id), network_monitor::network_monitor_attributes_t::NETWORK_MONITOR_GROUP, 0);
            attribute_store_set_child_reported(group, network_monitor::network_monitor_attributes_t::network_status, &status, sizeof(status));
        }

        // Fires a Wake Up Notification the way the Wake Up command class does, and runs the connector.
        void wake_up(zwave_node_id_t node_id)
        {
            attribute_store_node_t endpoint = attribute_store_get_node_child_by_type(node_id_node(node_id), ATTRIBUTE_ENDPOINT_ID, 0);
            if (endpoint == ATTRIBUTE_STORE_INVALID_NODE) {
                endpoint = attribute_store_add_node(ATTRIBUTE_ENDPOINT_ID, node_id_node(node_id));
            }
            component_connector connector;
            wake_up_notification_payload_t payload {attribute_store::attribute(endpoint)};
            auto result = connector.fire_event_async(static_cast<uint32_t>(command_class_wake_up_events_t::COMMAND_CLASS_WAKE_UP_NOTIFICATION_RECEIVED), payload);
            connector.run();
            result.get();
        }

        attribute_store::attribute home_node;
};

// ---------------------------------------------------------------------------
// Which nodes are held
// ---------------------------------------------------------------------------

// An always listening node can hear the assignment now, so it goes straight to
// Network Management and nothing is held.
TEST_F(ReturnRouteRequestsTest, RequestForListeningNodeGoesToNetworkManagement)
{
    const request_t request = priority_assign(LISTENING_NODE_ID);

    EXPECT_EQ(return_route_requests_submit(request), SL_STATUS_OK);

    ASSERT_EQ(submitted_to_network_management.size(), 1U);
    EXPECT_TRUE(same(submitted_to_network_management[0], request));
    EXPECT_EQ(held_count(LISTENING_NODE_ID), 0U);
}

// A FLiRS node is woken by the chip's beam, so it is not held either.
TEST_F(ReturnRouteRequestsTest, RequestForFlirsNodeGoesToNetworkManagement)
{
    const request_t request = priority_assign(FLIRS_NODE_ID);

    EXPECT_EQ(return_route_requests_submit(request), SL_STATUS_OK);

    ASSERT_EQ(submitted_to_network_management.size(), 1U);
    EXPECT_TRUE(same(submitted_to_network_management[0], request));
    EXPECT_EQ(held_count(FLIRS_NODE_ID), 0U);
}

// A sleeping node cannot hear the frames, so the request waits for its wake up.
TEST_F(ReturnRouteRequestsTest, RequestForSleepingNodeIsHeldInsteadOfSubmitted)
{
    EXPECT_EQ(return_route_requests_submit(priority_assign(SLEEPING_NODE_ID)), SL_STATUS_OK);

    EXPECT_TRUE(submitted_to_network_management.empty());
    EXPECT_EQ(held_count(SLEEPING_NODE_ID), 1U);
    EXPECT_TRUE(failures.empty());
}

// The result of Network Management is returned to the caller for nodes that are not held.
TEST_F(ReturnRouteRequestsTest, BusyNetworkManagementIsReturnedForListeningNode)
{
    network_management_status = SL_STATUS_BUSY;

    EXPECT_EQ(return_route_requests_submit(priority_assign(LISTENING_NODE_ID)), SL_STATUS_BUSY);
}

// A node that is not in the network cannot be given a route.
TEST_F(ReturnRouteRequestsTest, RequestForUnknownNodeIsNotFound)
{
    EXPECT_EQ(return_route_requests_submit(priority_assign(UNKNOWN_NODE_ID)), SL_STATUS_NOT_FOUND);

    EXPECT_TRUE(submitted_to_network_management.empty());
}

// ---------------------------------------------------------------------------
// Several requests for a sleeping node
// ---------------------------------------------------------------------------

// Latest wins: the older request for the same node, operation and destination
// is reported as superseded, and only the newer one reaches Network Management.
TEST_F(ReturnRouteRequestsTest, NewerRequestForSameNodeOperationAndDestinationSupersedesTheHeldOne)
{
    const request_t older = priority_assign(SLEEPING_NODE_ID, 2, ROUTE_SPEED_40K);
    const request_t newer = priority_assign(SLEEPING_NODE_ID, 4, ROUTE_SPEED_100K);

    ASSERT_EQ(return_route_requests_submit(older), SL_STATUS_OK);
    ASSERT_EQ(return_route_requests_submit(newer), SL_STATUS_OK);

    ASSERT_EQ(failures.size(), 1U);
    EXPECT_EQ(failures[0].failure, return_route_request_failure_t::superseded);
    EXPECT_TRUE(same(failures[0].request, older));
    EXPECT_EQ(held_count(SLEEPING_NODE_ID), 1U);

    wake_up(SLEEPING_NODE_ID);
    ASSERT_EQ(submitted_to_network_management.size(), 1U);
    EXPECT_TRUE(same(submitted_to_network_management[0], newer));
}

// Different operations do not replace each other, and keep the order they were made in.
TEST_F(ReturnRouteRequestsTest, DifferentOperationsAreHeldSideBySideInOrder)
{
    const request_t first  = delete_all(SLEEPING_NODE_ID);
    const request_t second = delete_suc(SLEEPING_NODE_ID);
    const request_t third  = priority_assign(SLEEPING_NODE_ID);
    ASSERT_EQ(return_route_requests_submit(first), SL_STATUS_OK);
    ASSERT_EQ(return_route_requests_submit(second), SL_STATUS_OK);
    ASSERT_EQ(return_route_requests_submit(third), SL_STATUS_OK);

    EXPECT_TRUE(failures.empty());
    EXPECT_EQ(held_count(SLEEPING_NODE_ID), 3U);

    wake_up(SLEEPING_NODE_ID);
    ASSERT_EQ(submitted_to_network_management.size(), 3U);
    EXPECT_TRUE(same(submitted_to_network_management[0], first));
    EXPECT_TRUE(same(submitted_to_network_management[1], second));
    EXPECT_TRUE(same(submitted_to_network_management[2], third));
}

// A replacing request is the newest one: it runs after the requests held since
// the one it replaced, so the node ends up with what the client asked last.
TEST_F(ReturnRouteRequestsTest, ReplacingRequestRunsAfterRequestsHeldSinceTheReplacedOne)
{
    // Assign, then delete, then assign another route: the last word is the second assign.
    const request_t first_assign  = priority_assign(SLEEPING_NODE_ID, 2, ROUTE_SPEED_40K);
    const request_t remove        = delete_all(SLEEPING_NODE_ID);
    const request_t second_assign = priority_assign(SLEEPING_NODE_ID, 4, ROUTE_SPEED_100K);
    ASSERT_EQ(return_route_requests_submit(first_assign), SL_STATUS_OK);
    ASSERT_EQ(return_route_requests_submit(remove), SL_STATUS_OK);
    ASSERT_EQ(return_route_requests_submit(second_assign), SL_STATUS_OK);

    // The first assign is replaced, and taking it out is not reported as a node removal.
    ASSERT_EQ(failures.size(), 1U);
    EXPECT_EQ(failures[0].failure, return_route_request_failure_t::superseded);
    EXPECT_TRUE(same(failures[0].request, first_assign));

    // The delete runs first, so it does not undo the second assign.
    wake_up(SLEEPING_NODE_ID);
    ASSERT_EQ(submitted_to_network_management.size(), 2U);
    EXPECT_TRUE(same(submitted_to_network_management[0], remove));
    EXPECT_TRUE(same(submitted_to_network_management[1], second_assign));
}

// A node keeps a return route per destination, so assigns to different
// destinations are held side by side and none of them is superseded.
TEST_F(ReturnRouteRequestsTest, AssignsToDifferentDestinationsDoNotSupersedeEachOther)
{
    // One route to ZPC, and one to another node of the network (repeater 2, 40k).
    const request_t to_zpc        = priority_assign(SLEEPING_NODE_ID);
    const request_t to_other_node = request_for(ZWAVE_NETWORK_MANAGEMENT_RETURN_ROUTE_ASSIGN_PRIORITY, SLEEPING_NODE_ID, LISTENING_NODE_ID, 2, ROUTE_SPEED_40K);
    ASSERT_EQ(return_route_requests_submit(to_zpc), SL_STATUS_OK);
    ASSERT_EQ(return_route_requests_submit(to_other_node), SL_STATUS_OK);

    EXPECT_TRUE(failures.empty());
    EXPECT_EQ(held_count(SLEEPING_NODE_ID), 2U);

    // Both are assigned at wake up, in the order they were made.
    wake_up(SLEEPING_NODE_ID);
    ASSERT_EQ(submitted_to_network_management.size(), 2U);
    EXPECT_TRUE(same(submitted_to_network_management[0], to_zpc));
    EXPECT_TRUE(same(submitted_to_network_management[1], to_other_node));
}

// A request for one node never replaces the request held for another node.
TEST_F(ReturnRouteRequestsTest, RequestsForDifferentNodesDoNotSupersedeEachOther)
{
    ASSERT_EQ(return_route_requests_submit(priority_assign(SLEEPING_NODE_ID)), SL_STATUS_OK);
    ASSERT_EQ(return_route_requests_submit(priority_assign(OTHER_SLEEPING_NODE_ID)), SL_STATUS_OK);

    EXPECT_TRUE(failures.empty());
    EXPECT_EQ(held_count(SLEEPING_NODE_ID), 1U);
    EXPECT_EQ(held_count(OTHER_SLEEPING_NODE_ID), 1U);
}

// ---------------------------------------------------------------------------
// Wake up
// ---------------------------------------------------------------------------

// On Wake Up Notification the request goes to Network Management exactly as it
// was made, the attribute is removed, and nothing is reported as failed.
TEST_F(ReturnRouteRequestsTest, WakeUpHandsHeldRequestToNetworkManagementAndRemovesIt)
{
    const request_t request = priority_assign(SLEEPING_NODE_ID, 4, ROUTE_SPEED_100K);
    ASSERT_EQ(return_route_requests_submit(request), SL_STATUS_OK);

    wake_up(SLEEPING_NODE_ID);

    ASSERT_EQ(submitted_to_network_management.size(), 1U);
    EXPECT_TRUE(same(submitted_to_network_management[0], request));
    EXPECT_EQ(held_count(SLEEPING_NODE_ID), 0U);
    EXPECT_TRUE(failures.empty()) << "Removing the attribute on release is not a node removal";
}

// A node waking up has no business with the requests held for other nodes.
TEST_F(ReturnRouteRequestsTest, WakeUpOfOneNodeLeavesOtherNodesRequestsHeld)
{
    ASSERT_EQ(return_route_requests_submit(priority_assign(OTHER_SLEEPING_NODE_ID)), SL_STATUS_OK);

    wake_up(SLEEPING_NODE_ID);

    EXPECT_TRUE(submitted_to_network_management.empty());
    EXPECT_EQ(held_count(OTHER_SLEEPING_NODE_ID), 1U);
}

// Without a held request, the wake up does nothing.
TEST_F(ReturnRouteRequestsTest, WakeUpWithoutHeldRequestSubmitsNothing)
{
    wake_up(SLEEPING_NODE_ID);

    EXPECT_TRUE(submitted_to_network_management.empty());
    EXPECT_TRUE(failures.empty());
}

// The request is held in the attribute store, so a restart does not lose it:
// a module that starts up again releases what the previous run held.
TEST_F(ReturnRouteRequestsTest, RequestHeldBeforeRestartIsReleasedAfterIt)
{
    const request_t request = priority_assign(SLEEPING_NODE_ID);
    ASSERT_EQ(return_route_requests_submit(request), SL_STATUS_OK);

    ASSERT_EQ(SL_STATUS_OK, return_route_requests_init(record_failure));
    wake_up(SLEEPING_NODE_ID);

    ASSERT_EQ(submitted_to_network_management.size(), 1U);
    EXPECT_TRUE(same(submitted_to_network_management[0], request));
}

// Network Management that is busy at wake up cannot take the request: it is
// reported as busy instead of staying held, so that the client gets its one report.
TEST_F(ReturnRouteRequestsTest, WakeUpReportsBusyWhenNetworkManagementIsBusy)
{
    const request_t request = priority_assign(SLEEPING_NODE_ID);
    ASSERT_EQ(return_route_requests_submit(request), SL_STATUS_OK);
    network_management_status = SL_STATUS_BUSY;

    wake_up(SLEEPING_NODE_ID);

    ASSERT_EQ(failures.size(), 1U);
    EXPECT_EQ(failures[0].failure, return_route_request_failure_t::busy);
    EXPECT_TRUE(same(failures[0].request, request));
    EXPECT_EQ(held_count(SLEEPING_NODE_ID), 0U);
}

// Any other refusal of Network Management is a failure of the operation.
TEST_F(ReturnRouteRequestsTest, WakeUpReportsOperationFailedWhenNetworkManagementRefuses)
{
    ASSERT_EQ(return_route_requests_submit(priority_assign(SLEEPING_NODE_ID)), SL_STATUS_OK);
    network_management_status = SL_STATUS_FAIL;

    wake_up(SLEEPING_NODE_ID);

    ASSERT_EQ(failures.size(), 1U);
    EXPECT_EQ(failures[0].failure, return_route_request_failure_t::operation_failed);
}

// A value that is not a request, for example from a damaged database, is dropped
// without being submitted.
TEST_F(ReturnRouteRequestsTest, HeldValueThatIsNotARequestIsDroppedAtWakeUp)
{
    const uint8_t truncated[TRUNCATED_VALUE_SIZE] = {};
    attribute_store_node_t held                   = attribute_store_add_node(ATTRIBUTE_PENDING_RETURN_ROUTE_REQUEST, node_id_node(SLEEPING_NODE_ID));
    ASSERT_EQ(SL_STATUS_OK, attribute_store_set_reported(held, truncated, sizeof(truncated)));

    wake_up(SLEEPING_NODE_ID);

    EXPECT_TRUE(submitted_to_network_management.empty());
    EXPECT_EQ(held_count(SLEEPING_NODE_ID), 0U);
}

// ---------------------------------------------------------------------------
// Giving up
// ---------------------------------------------------------------------------

// When the network monitor marks the node offline, it missed its wake ups: the
// held requests time out.
TEST_F(ReturnRouteRequestsTest, NodeGoingOfflineTimesOutItsHeldRequests)
{
    const request_t assign = priority_assign(SLEEPING_NODE_ID);
    const request_t remove = delete_all(SLEEPING_NODE_ID);
    ASSERT_EQ(return_route_requests_submit(assign), SL_STATUS_OK);
    ASSERT_EQ(return_route_requests_submit(remove), SL_STATUS_OK);

    set_network_status(SLEEPING_NODE_ID, NETWORK_MONITOR_NETWORK_STATUS_OFFLINE);

    ASSERT_EQ(failures.size(), 2U);
    EXPECT_EQ(failures[0].failure, return_route_request_failure_t::timeout);
    EXPECT_TRUE(same(failures[0].request, assign));
    EXPECT_EQ(failures[1].failure, return_route_request_failure_t::timeout);
    EXPECT_TRUE(same(failures[1].request, remove));
    EXPECT_EQ(held_count(SLEEPING_NODE_ID), 0U);
}

// Other status changes, for example going back online, keep the request held.
TEST_F(ReturnRouteRequestsTest, NodeStatusOtherThanOfflineKeepsRequestHeld)
{
    ASSERT_EQ(return_route_requests_submit(priority_assign(SLEEPING_NODE_ID)), SL_STATUS_OK);

    set_network_status(SLEEPING_NODE_ID, NETWORK_MONITOR_NETWORK_STATUS_ONLINE_INTERVIEWING);

    EXPECT_TRUE(failures.empty());
    EXPECT_EQ(held_count(SLEEPING_NODE_ID), 1U);
}

// Another node going offline does not time out this node's request.
TEST_F(ReturnRouteRequestsTest, OtherNodeGoingOfflineKeepsRequestHeld)
{
    ASSERT_EQ(return_route_requests_submit(priority_assign(SLEEPING_NODE_ID)), SL_STATUS_OK);

    set_network_status(OTHER_SLEEPING_NODE_ID, NETWORK_MONITOR_NETWORK_STATUS_OFFLINE);

    EXPECT_TRUE(failures.empty());
    EXPECT_EQ(held_count(SLEEPING_NODE_ID), 1U);
}

// A node removed from the network can never wake up for its requests.
TEST_F(ReturnRouteRequestsTest, RemovedNodeFailsItsHeldRequestsAsNodeRemoved)
{
    const request_t assign = priority_assign(SLEEPING_NODE_ID);
    const request_t remove = delete_suc(SLEEPING_NODE_ID);
    ASSERT_EQ(return_route_requests_submit(assign), SL_STATUS_OK);
    ASSERT_EQ(return_route_requests_submit(remove), SL_STATUS_OK);

    ASSERT_EQ(SL_STATUS_OK, attribute_store_delete_node(node_id_node(SLEEPING_NODE_ID)));

    ASSERT_EQ(failures.size(), 2U);
    EXPECT_EQ(failures[0].failure, return_route_request_failure_t::node_removed);
    EXPECT_TRUE(same(failures[0].request, assign));
    EXPECT_EQ(failures[1].failure, return_route_request_failure_t::node_removed);
    EXPECT_TRUE(same(failures[1].request, remove));
}

// Removing a node that holds nothing reports nothing.
TEST_F(ReturnRouteRequestsTest, RemovedNodeWithoutHeldRequestReportsNothing)
{
    ASSERT_EQ(SL_STATUS_OK, attribute_store_delete_node(node_id_node(SLEEPING_NODE_ID)));

    EXPECT_TRUE(failures.empty());
}
