#!/usr/bin/env python3
"""Independent CE-1 vectors for the Stage-4 event envelope.

This deliberately uses only Python's standard library. It is a second-language
check of canonical event bytes and hashes; it does not decode or apply CTBO.
"""

import base64
import hashlib
import json
from pathlib import Path
import unittest


def canonical(value):
    return json.dumps(
        value, ensure_ascii=False, sort_keys=True, separators=(",", ":"),
        allow_nan=False,
    ).encode("utf-8")


def event(event_type, payload, seq):
    return {
        "actor": "alice@example.net",
        "conversation_id": "00000000000000000000000000000001@example.net",
        "occurred_at": 1700000000123,
        "origin_host": "example.net",
        "payload": payload,
        "recorded_at": 1700000000456,
        "seq": seq,
        "type": event_type,
    }


def load_v2_event():
    return json.loads((Path(__file__).parent / "event-v2.json").read_text(encoding="utf-8"))


def load_v1_history():
    return json.loads((Path(__file__).parent / "history-v1.json").read_text(encoding="utf-8"))


class ProtocolVectors(unittest.TestCase):
    def test_legacy_replace_bytes_and_hash_remain_fixed(self):
        old = event("block.replace_body", {
            "block_id": "4b1c0000-0000-4000-8000-000000000001",
            "body": "café",
            "body_format": "text/plain",
            "expected_revision": 1,
        }, 1)
        encoded = canonical(old)
        self.assertEqual(encoded.decode("utf-8"),
            '{"actor":"alice@example.net","conversation_id":"00000000000000000000000000000001@example.net",'
            '"occurred_at":1700000000123,"origin_host":"example.net","payload":{"block_id":"4b1c0000-0000-4000-8000-000000000001",'
            '"body":"café","body_format":"text/plain","expected_revision":1},"recorded_at":1700000000456,"seq":1,"type":"block.replace_body"}')
        self.assertNotIn("document_update", old["payload"])
        self.assertEqual(hashlib.sha256(encoded).digest()[:16].hex(),
                         "b48f5adf0003f69baeebdd0760baa22b")
        self.assertEqual(hashlib.sha256(bytes(21) + encoded).digest()[:21].hex(),
                         "26ba9e4cac4acdf67cd94f60629f178b9eed437e44")

    def test_delta_event_envelope_bytes_and_chain(self):
        current = load_v2_event()
        self.assertEqual(set(current), {
            "actor", "conversation_id", "occurred_at", "origin_host", "payload",
            "recorded_at", "seq", "type", "event_id", "prev_hash", "history_hash",
        })
        self.assertEqual(current["type"], "block.apply_delta")
        self.assertEqual(current["seq"], 3)
        self.assertEqual(current["conversation_id"].rsplit("@", 1)[1], current["origin_host"])
        self.assertEqual(set(current["payload"]), {"block_id", "delta", "document_epoch", "reply"})
        self.assertEqual(current["payload"]["document_epoch"], 1)
        self.assertIsNone(current["payload"]["reply"])
        delta = current["payload"]["delta"]
        self.assertTrue(delta.startswith("wdlt1:"))
        raw = base64.urlsafe_b64decode(delta[6:] + "=" * ((4 - len(delta[6:]) % 4) % 4))
        self.assertEqual(base64.urlsafe_b64encode(raw).decode().rstrip("="), delta[6:])
        self.assertTrue(raw.startswith(b"CTBO0002:"))
        self.assertLessEqual(len(raw), 1_048_576)
        canonical_fields = ("actor", "conversation_id", "occurred_at", "origin_host",
                            "payload", "recorded_at", "seq", "type")
        current = {key: current[key] for key in canonical_fields}
        encoded = canonical(current)
        self.assertLessEqual(len(encoded), 2_097_152)
        fixture = load_v2_event()
        self.assertEqual(hashlib.sha256(encoded).digest()[:16].hex(), fixture["event_id"])
        previous = bytes.fromhex(fixture["prev_hash"])
        history = bytes(21)
        for old in load_v1_history():
            old_encoded = canonical({key: old[key] for key in canonical_fields})
            self.assertEqual(hashlib.sha256(old_encoded).digest()[:16].hex(), old["event_id"])
            self.assertEqual(hashlib.sha256(history + old_encoded).digest()[:21].hex(),
                             old["history_hash"])
            if old["prev_hash"] is None:
                self.assertEqual(old["seq"], 1)
            else:
                self.assertEqual(bytes.fromhex(old["prev_hash"]), history)
            history = bytes.fromhex(old["history_hash"])
        self.assertEqual(previous, history)
        self.assertEqual(hashlib.sha256(previous + encoded).digest()[:21].hex(),
                         fixture["history_hash"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
