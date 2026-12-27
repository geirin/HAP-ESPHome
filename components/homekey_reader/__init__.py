"""Shared interface for NFC readers that can run HomeKey transactions.

This component has no configuration of its own. Reader components (pn532, pn71xx)
load it automatically and implement the HomeKeyReader C++ interface, so the
homekit lock can use any of them through `nfc_id`.
"""

import esphome.codegen as cg

CODEOWNERS = ["@geirin"]

homekey_reader_ns = cg.esphome_ns.namespace("homekey_reader")
HomeKeyReader = homekey_reader_ns.class_("HomeKeyReader")
