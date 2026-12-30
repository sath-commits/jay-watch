"""Everything a request handler or the scheduler needs, in one place."""

from __future__ import annotations

from dataclasses import dataclass
from typing import Callable

import httpx

from .config import Settings
from .db import DB
from .firmware import FirmwareStore
from .mailer import Mailer
from .sheet import SheetService
from .whatsapp import WhatsApp
from .words import Words


@dataclass
class Ctx:
    settings: Settings
    db: DB
    http: httpx.Client
    clock: Callable[[], int]
    mailer: Mailer
    sheet: SheetService
    words: Words
    wa: WhatsApp
    fw: FirmwareStore
