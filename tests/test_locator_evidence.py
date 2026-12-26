"""Punch and locator receipt regression, using in-memory bridge envelopes."""
from unittest import TestCase
from unittest.mock import Mock

from cubase_mcp.adapters import transport_ops as transport
from cubase_mcp.core.host import Project


def project(build):
    return Project(1, 2, "aa", build, capabilities=frozenset({
        "inspect_native_transport_positions", "set_transport_locators",
        "set_transport_playback", "inspect_transport_playback"}))


BEFORE = dict(left_seconds=6., right_seconds=12., punch_in_seconds=4., punch_out_seconds=5.,
              punch_linked_to_cycle=False, position_seconds=3., playing=False,
              recording=False, cycle_enabled=False)
AFTER = dict(BEFORE, left_seconds=1., right_seconds=2.)


class LocatorEvidence(TestCase):
    def move_once(self, build, before=BEFORE, after=AFTER):
        session = Mock()
        session.call.return_value = dict(id=199, submitted=True, effect_verified=True,
                                         ok=True, before=before, after=after, error=None)
        out = transport.set_transport_seconds(session, project(build), "set_locators",
                                              left_seconds=1., right_seconds=2.)
        session.call.assert_called_once()
        return out

    def test_legacy_public_readers_have_their_own_warning(self):
        for build in ("186d9d44222d88f8", "580fc50bdfcf5aca"):
            with self.subTest(build=build):
                session = Mock()
                session.call.return_value = dict(ok=True, after=AFTER)
                row = transport.read_native_transport_positions(session, project(build))
                session.call.assert_called_once()
                self.assertEqual("legacy_pre_post_roll", row["punch_reader"])
                self.assertIn("pre/post-roll", row["punch_warning"])
                move = self.move_once(build)
                self.assertEqual("applied", move["status"])
                self.assertEqual("unverified", move["punch_points"])
                for key in ("before", "after"):
                    self.assertEqual(row["punch_warning"], move[key]["punch_warning"])
        self.assertNotIn("punch_warning", AFTER)

    def test_unknown_reader_is_not_declared_native(self):
        outcome = self.move_once("ffffffffffffffff")
        self.assertEqual("unverified", outcome["punch_points"])
        self.assertNotIn("punch_reader", outcome["after"])
        self.assertIn("punch_warning", outcome["after"])
        self.assertEqual(4., outcome["after"]["punch_in_seconds"])

    def test_native_tag_preserves_unlinked_and_reports_linked_points(self):
        before = dict(BEFORE, punch_reader="native_punch_in_out")
        after = dict(AFTER, punch_reader="native_punch_in_out")
        plain = self.move_once("fresh", before, after)
        self.assertNotIn("punch_warning", plain["after"])
        self.assertEqual("unchanged", plain["punch_points"])
        moved = self.move_once("fresh", dict(before, punch_linked_to_cycle=True,
            punch_in_seconds=6., punch_out_seconds=12.), dict(after, punch_linked_to_cycle=True,
            punch_in_seconds=1., punch_out_seconds=2.))
        self.assertEqual("followed_locators", moved["punch_points"])

    def test_unexpected_punch_change_does_not_replay(self):
        outcome = self.move_once("fresh", dict(BEFORE, punch_reader="native_punch_in_out"),
            dict(AFTER, punch_reader="native_punch_in_out", punch_out_seconds=9.))
        self.assertEqual("unconfirmed", outcome["status"])
        self.assertEqual("unexpected_change", outcome["punch_points"])
        self.assertFalse(outcome["automatic_retry_allowed"])
