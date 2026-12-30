"""Settings, read once from the environment. Nothing here is logged."""

from __future__ import annotations

import os
import re
from dataclasses import dataclass, field
from pathlib import Path
from typing import Mapping

BOARD_ID = "watch-206"
PROJECT_NAME = "jay-watch"
PARENT1 = 1
PARENT2 = 2
# What messages and emails call everyone. Set them on the server, not here.
CHILD = os.environ.get("CHILD_NAME", "").strip() or "your child"
CHILD_START = CHILD[:1].upper() + CHILD[1:]  # at the start of a sentence
PARENT_NAMES = {PARENT1: os.environ.get("PARENT1_NAME", "").strip() or "Dad",
                PARENT2: os.environ.get("PARENT2_NAME", "").strip() or "Mom"}


def _digits(value: str) -> str:
    return re.sub(r"\D", "", value or "")


@dataclass(frozen=True)
class Settings:
    watch_key: str = ""
    admin_key: str = ""
    data_dir: Path = Path("./data")
    sheet_id: str = ""
    google_sa_json: str = ""
    sheet_gids: tuple[int, ...] = (0, 1, 2, 3, 4, 5, 6)
    sheet_fixture: str = ""
    resend_api_key: str = ""
    email_to: tuple[str, ...] = ()
    email_parent1_voice: str = ""  # gets her voice messages to Dad as well as email_to, and nothing else
    email_parent2: str = ""  # her messages to Mom go here only; without it, to email_to
    email_from: str = "Family watch <onboarding@resend.dev>"
    tz_name: str = "America/Los_Angeles"
    wa_token: str = ""
    wa_phone_id: str = ""
    wa_business_id: str = ""  # only when the token does not name its account
    wa_verify_token: str = ""
    wa_app_secret: str = ""
    wa_template: str = "watch_message_waiting"
    wa_template_lang: str = "en_US"
    parents: Mapping[int, str] = field(default_factory=dict)
    tamil_words: bool = False  # a Tamil word of the day next to the English one
    calendar_ics_url: str = ""  # a secret: Google Calendar's "secret address in iCal format"

    @property
    def calendar_enabled(self) -> bool:
        return self.calendar_ics_url.lower().startswith("https://")

    @property
    def sheet_enabled(self) -> bool:
        return bool(self.sheet_fixture or self.sheet_id)

    @property
    def email_enabled(self) -> bool:
        return bool(self.resend_api_key and self.email_to)

    @property
    def wa_enabled(self) -> bool:
        return bool(self.wa_token and self.wa_phone_id)

    def parent_of(self, phone: str) -> int | None:
        """Which parent a WhatsApp sender is, or None for anyone else."""
        digits = _digits(phone)
        for parent, number in self.parents.items():
            if digits and digits == number:
                return parent
        return None

    @classmethod
    def from_env(cls, env: Mapping[str, str] | None = None) -> "Settings":
        e = os.environ if env is None else env

        def get(name: str, default: str = "") -> str:
            return (e.get(name) or default).strip()

        parents = {}
        for parent, name in ((PARENT1, "PARENT1_PHONE"), (PARENT2, "PARENT2_PHONE")):
            number = _digits(get(name))
            if number:
                parents[parent] = number
        gids = tuple(int(g) for g in get("SHEET_GIDS", "0,1,2,3,4,5,6").replace(" ", "").split(",") if g.isdigit())
        return cls(
            watch_key=get("WATCH_KEY"),
            admin_key=get("ADMIN_KEY"),
            data_dir=Path(get("DATA_DIR", "./data")),
            sheet_id=get("SHEET_ID"),
            google_sa_json=get("GOOGLE_SERVICE_ACCOUNT_JSON"),
            sheet_gids=gids,
            sheet_fixture=get("SHEET_FIXTURE"),
            resend_api_key=get("RESEND_API_KEY"),
            email_to=tuple(a.strip() for a in get("EMAIL_TO").split(",") if a.strip()),
            email_parent1_voice=get("EMAIL_PARENT1_VOICE").strip(),
            email_parent2=get("EMAIL_PARENT2").strip(),
            email_from=get("EMAIL_FROM", "Family watch <onboarding@resend.dev>"),
            tz_name=get("TZ_NAME", "America/Los_Angeles"),
            wa_token=get("WA_TOKEN"),
            wa_phone_id=get("WA_PHONE_ID"),
            wa_business_id=get("WA_BUSINESS_ID"),
            wa_verify_token=get("WA_VERIFY_TOKEN"),
            wa_app_secret=get("WA_APP_SECRET"),
            wa_template=get("WA_TEMPLATE", "watch_message_waiting"),
            wa_template_lang=get("WA_TEMPLATE_LANG", "en_US"),
            parents=parents,
            calendar_ics_url=get("CALENDAR_ICS_URL"),
            tamil_words=get("TAMIL_WORDS").lower() in ("1", "true", "yes", "on"),
        )
