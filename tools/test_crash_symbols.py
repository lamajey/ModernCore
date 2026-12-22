# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0
"""Checks for tools/crash_symbols.py. Run: python3 -m unittest tools/test_crash_symbols.py"""

import unittest

import crash_symbols as symbols_mod
from crash_symbols import HEADER, Hit, Symbol, describe, load_table, parse_header, symbolize

HEADER_TEXT = """
constexpr uintptr_t kDefaultRenderCB           = 0x00756DF0u;
constexpr uintptr_t kD3D9AtomicAllInOne        = 0x007575F0u;
constexpr uintptr_t kD3D9DefaultInstance       = 0x007578C0u;
constexpr uintptr_t kD3D9DefaultReinstance     = 0x00758270u;
constexpr uint16_t  kExeCheckVal               = 0x94BFu;
constexpr uint32_t  kProfileImageBase          = 0x00400000u;
constexpr uintptr_t kDuplicate                 = 0x007578C0u;
constexpr uintptr_t kOutsideImage              = 0x7FFE0000u;
"""


class ParseHeaderTests(unittest.TestCase):
    def test_code_addresses_only_in_order(self):
        names = [s.name for s in parse_header(HEADER_TEXT)]
        self.assertEqual(names, ["kDefaultRenderCB", "kD3D9AtomicAllInOne",
                                 "kD3D9DefaultInstance", "kD3D9DefaultReinstance"])
        self.assertNotIn("kExeCheckVal", names)
        self.assertNotIn("kOutsideImage", names)

    def test_duplicate_address_keeps_first_name(self):
        names = [s.name for s in parse_header(HEADER_TEXT)]
        self.assertEqual(names.count("kD3D9DefaultInstance"), 1)
        self.assertNotIn("kDuplicate", names)

    def test_empty_header_gives_no_symbols(self):
        self.assertEqual(parse_header(""), ())
        self.assertEqual(parse_header(None), ())


class SymbolizeTests(unittest.TestCase):
    def setUp(self):
        self.symbols = parse_header(HEADER_TEXT)

    def test_nearest_symbol_below_address(self):
        hit = symbolize(0x007580A0, self.symbols)
        self.assertIsInstance(hit, Hit)
        self.assertEqual(hit.symbol.name, "kD3D9DefaultInstance")
        self.assertEqual(hit.offset, 0x7E0)
        self.assertTrue(hit.near)

    def test_far_symbol_is_flagged(self):
        self.assertFalse(symbolize(0x0075F000, self.symbols).near)

    def test_address_below_first_symbol_has_no_name(self):
        self.assertIsNone(symbolize(0x00300000, self.symbols))
        self.assertIsNone(symbolize(None, self.symbols))

    def test_describe_builds_comment_line(self):
        self.assertTrue(describe(0x007580A0, self.symbols).startswith(
            "`0x007580A0` = `kD3D9DefaultInstance`"))
        self.assertIn("+ 0x7E0", describe(0x007580A0, self.symbols))
        self.assertEqual(describe(0x00300000, self.symbols), "")

    def test_hooked_flag(self):
        self.assertTrue(symbolize(0x007580A0, self.symbols).hooked)
        self.assertFalse(Hit(Symbol("kPlain", 0x00400000), 0x00400010).hooked)


class RealHeaderTests(unittest.TestCase):
    def test_repository_header_parses(self):
        table = load_table()
        self.assertGreater(len(table), 50)
        self.assertIn("kD3D9DefaultInstance", [s.name for s in table])

    def test_missing_header_is_not_an_error(self):
        self.assertEqual(load_table("/nonexistent/gta_addrs.h"), ())
        self.assertTrue(HEADER.exists(), "src/core/gta_addrs.h должна лежать в репозитории")

    def test_default_table_is_loaded_once(self):
        symbols_mod._TABLE = None
        try:
            self.assertGreater(len(symbols_mod.table()), 50)
            self.assertIs(symbols_mod.table(), symbols_mod.table())
        finally:
            symbols_mod._TABLE = None


if __name__ == "__main__":
    unittest.main()
