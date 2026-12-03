/*
 * Copyright 2026 Ayatana Indicators contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 3.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

/* The per-role volume actions (volume-alert, volume-multimedia,
 * volume-alarm, volume-phone) of the service, driven through the
 * exported action group with a mocked VolumeControl. */

#include <functional>
#include <memory>

#include <gtest/gtest.h>
#include <gio/gio.h>
#include <libdbustest/dbus-test.h>

extern "C" {
#include "indicator-sound-service.h"
#include "vala-mocks.h"
}

class RoleVolumeTest : public ::testing::Test
{
    protected:
        DbusTestService * service = nullptr;
        GDBusConnection * session = nullptr;

        IndicatorSoundOptions * options = nullptr;
        VolumeControl * volume = nullptr;
        MediaPlayerList * players = nullptr;
        VolumeWarning * warning = nullptr;
        AccountsServiceAccess * access = nullptr;
        IndicatorSoundService * sound = nullptr;
        GActionGroup * actions = nullptr;

        virtual void SetUp() {
            g_setenv("GSETTINGS_SCHEMA_DIR", SCHEMA_DIR, TRUE);
            g_setenv("GSETTINGS_BACKEND", "memory", TRUE);

            service = dbus_test_service_new(nullptr);
            dbus_test_service_set_bus(service, DBUS_TEST_SERVICE_BUS_SESSION);
            dbus_test_service_start_tasks(service);

            session = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
            ASSERT_NE(nullptr, session);
            g_dbus_connection_set_exit_on_close(session, FALSE);
        }

        virtual void TearDown() {
            g_clear_object(&actions);
            g_clear_object(&sound);
            g_clear_object(&access);
            g_clear_object(&warning);
            g_clear_object(&players);
            g_clear_object(&volume);
            g_clear_object(&options);
            g_clear_object(&session);
            g_clear_object(&service);
        }

        static gboolean timeout_cb (gpointer user_data) {
            g_main_loop_quit(static_cast<GMainLoop *>(user_data));
            return G_SOURCE_REMOVE;
        }

        void loop (unsigned int ms) {
            GMainLoop * l = g_main_loop_new(nullptr, FALSE);
            g_timeout_add(ms, timeout_cb, l);
            g_main_loop_run(l);
            g_main_loop_unref(l);
        }

        /* Starts the service; mock_setup runs on the mock before the
         * service reads it. */
        void start(std::function<void(VolumeControlMock *)> mock_setup = nullptr) {
            options = INDICATOR_SOUND_OPTIONS(options_mock_new());
            volume = VOLUME_CONTROL(volume_control_mock_new(options));
            if (mock_setup)
                mock_setup(VOLUME_CONTROL_MOCK(volume));
            players = MEDIA_PLAYER_LIST(media_player_list_mock_new());
            warning = VOLUME_WARNING(volume_warning_mock_new(options));
            access = accounts_service_access_new();
            sound = indicator_sound_service_new(players, volume, nullptr, options, warning, access);

            actions = G_ACTION_GROUP(g_dbus_action_group_get(session,
                    g_dbus_connection_get_unique_name(session),
                    "/org/ayatana/indicator/sound"));
            g_strfreev(g_action_group_list_actions(actions));
            for (int i = 0; i < 50 && !g_action_group_has_action(actions, "volume-alarm"); i++)
                loop(20);
        }

        double state (const char * action) {
            GVariant * v = g_action_group_get_action_state(actions, action);
            if (v == nullptr)
                return -1.0;
            double d = g_variant_get_double(v);
            g_variant_unref(v);
            return d;
        }
};

TEST_F(RoleVolumeTest, FourRoleActionsExist) {
    start();
    EXPECT_TRUE(g_action_group_has_action(actions, "volume-alert"));
    EXPECT_TRUE(g_action_group_has_action(actions, "volume-multimedia"));
    EXPECT_TRUE(g_action_group_has_action(actions, "volume-alarm"));
    EXPECT_TRUE(g_action_group_has_action(actions, "volume-phone"));
}

TEST_F(RoleVolumeTest, InitialStateIsRoleVolume) {
    start([](VolumeControlMock * m) {
        volume_control_set_role_volume(VOLUME_CONTROL(m), VOLUME_CONTROL_STREAM_ALARM, 0.7);
    });
    EXPECT_DOUBLE_EQ(0.7, state("volume-alarm"));
}

TEST_F(RoleVolumeTest, ChangeStateWritesOnlyThatRole) {
    start();
    g_action_group_change_action_state(actions, "volume-alarm", g_variant_new_double(0.4));
    loop(200);
    auto mock = VOLUME_CONTROL_MOCK(volume);
    EXPECT_EQ(VOLUME_CONTROL_STREAM_ALARM, volume_control_mock_get_mock_last_set_role(mock));
    EXPECT_DOUBLE_EQ(0.4, volume_control_mock_get_mock_last_set_volume(mock));
    EXPECT_EQ(1, volume_control_mock_get_mock_set_count(mock));
}

TEST_F(RoleVolumeTest, ChangeStateIsClamped) {
    start();
    g_action_group_change_action_state(actions, "volume-multimedia", g_variant_new_double(1.7));
    loop(200);
    EXPECT_DOUBLE_EQ(1.0, volume_control_mock_get_mock_last_set_volume(VOLUME_CONTROL_MOCK(volume)));
}

TEST_F(RoleVolumeTest, OutsideChangeUpdatesState) {
    start();
    g_signal_emit_by_name(volume, "role-volume-changed", VOLUME_CONTROL_STREAM_MULTIMEDIA, 0.25);
    loop(200);
    EXPECT_DOUBLE_EQ(0.25, state("volume-multimedia"));
    EXPECT_NE(0.25, state("volume-alert"));
}

TEST_F(RoleVolumeTest, UnavailableRoleIsDisabled) {
    start([](VolumeControlMock * m) {
        volume_control_mock_mock_set_role_available(m, VOLUME_CONTROL_STREAM_PHONE, FALSE);
    });
    EXPECT_FALSE(g_action_group_get_action_enabled(actions, "volume-phone"));
    EXPECT_TRUE(g_action_group_get_action_enabled(actions, "volume-alert"));

    volume_control_mock_mock_set_role_available(VOLUME_CONTROL_MOCK(volume), VOLUME_CONTROL_STREAM_PHONE, TRUE);
    loop(200);
    EXPECT_TRUE(g_action_group_get_action_enabled(actions, "volume-phone"));
}
