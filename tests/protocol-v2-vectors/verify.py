#!/usr/bin/env python3
"""Independent CE-1 vectors for the Stage-4 event envelope.

This deliberately uses only Python's standard library. It is a second-language
check of canonical event bytes and hashes; it does not decode or apply CTBO.
"""

import base64
import hashlib
import json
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
        delta = "wdlt1:AAECAw"
        raw = base64.urlsafe_b64decode(delta[6:] + "==")
        self.assertEqual(raw, bytes((0, 1, 2, 3)))
        self.assertEqual(base64.urlsafe_b64encode(raw).decode().rstrip("="), delta[6:])
        current = event("block.apply_delta", {
            "block_id": "4b1c0000-0000-4000-8000-000000000001",
            "delta": delta,
            "document_epoch": 1,
            "reply": None,
        }, 2)
        encoded = canonical(current)
        self.assertEqual(hashlib.sha256(encoded).digest()[:16].hex(),
                         "ad79e7d99b57c43363b676278632935b")
        previous = bytes.fromhex("26ba9e4cac4acdf67cd94f60629f178b9eed437e44")
        self.assertEqual(hashlib.sha256(previous + encoded).digest()[:21].hex(),
                         "d5047f7cb56552e5e12e25471a91cf97261bf87ae3")


if __name__ == "__main__":
    unittest.main(verbosity=2)
