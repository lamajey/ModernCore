# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0
"""Turn a crash address from a report into a name from src/core/gta_addrs.h.

Pure parsing, no game binary and no network: the header already lists every address
ModernCore knows about, so the nearest entry below the faulting address plus the
offset is usually enough to tell which function the reporter crashed in.
"""

import re
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HEADER = ROOT / "src" / "core" / "gta_addrs.h"

# constexpr uintptr_t kName = 0x005D9900u;
ENTRY = re.compile(r"constexpr\s+uintptr_t\s+(k\w+)\s*=\s*(0x[0-9A-Fa-f]+)u?\s*;")
# GTA's own image: code starts at the PE base, the last static data sits below 16 MiB.
IMAGE_RANGE = (0x00400000, 0x01000000)
# An offset larger than this means the nearest known name is probably a different function.
NEAR_OFFSET = 0x2000

# Names ModernCore hooks or reads inside; naming them tells the reader whose code this is.
HOOKED = frozenset({
    "kDefaultRenderCB",
    "kD3D9AtomicAllInOne",
    "kD3D9DefaultInstance",
    "kD3D9DefaultReinstance",
    "kCarEnvMapRenderCB",
})


@dataclass(frozen=True)
class Symbol:
    name: str
    address: int


@dataclass(frozen=True)
class Hit:
    """The nearest symbol at or below an address, with the distance to it."""
    symbol: Symbol
    address: int

    @property
    def offset(self):
        return self.address - self.symbol.address

    @property
    def near(self):
        return self.offset <= NEAR_OFFSET

    @property
    def hooked(self):
        return self.symbol.name in HOOKED

    def describe(self):
        text = f"`0x{self.address:08X}` = `{self.symbol.name}` + 0x{self.offset:X}"
        if not self.near:
            text += " (далеко от имени, возможно другая функция)"
        return text


def parse_header(text):
    """Every code address in the header, sorted, without duplicates."""
    seen = {}
    for match in ENTRY.finditer(text or ""):
        value = int(match.group(2), 16)
        if IMAGE_RANGE[0] <= value < IMAGE_RANGE[1]:
            seen.setdefault(value, match.group(1))
    return tuple(Symbol(seen[addr], addr) for addr in sorted(seen))


def load_table(path=HEADER):
    try:
        return parse_header(Path(path).read_text(encoding="utf-8"))
    except OSError:
        return ()


_TABLE = None


def table():
    global _TABLE
    if _TABLE is None:
        _TABLE = load_table()
    return _TABLE


def symbolize(address, symbols=None):
    """The nearest name at or below the address, or None when the header has none."""
    if address is None:
        return None
    symbols = table() if symbols is None else symbols
    best = None
    for symbol in symbols:
        if symbol.address > address:
            break
        best = symbol
    return Hit(best, address) if best else None


def describe(address, symbols=None):
    """One line for a report comment, or an empty string when nothing matches."""
    hit = symbolize(address, symbols)
    return hit.describe() if hit else ""
