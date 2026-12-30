"""Google Sheets read. Two ways in:

- GoogleSheetFetcher: one values.batchGet call with a service account.
- LinkSheetFetcher: a Sheet shared as "anyone with the link can view", read
  with no credentials as one CSV export per tab.
"""

from __future__ import annotations

import csv
import io
import json
import logging
import time
from concurrent.futures import ThreadPoolExecutor
from typing import Any, Mapping

import httpx
from google.auth import exceptions as auth_exceptions
from google.auth import transport
from google.oauth2 import service_account

from .sheet import BONUS, EGGS, SheetFetchError, Tabs

log = logging.getLogger("google")

SCOPES = ["https://www.googleapis.com/auth/spreadsheets.readonly"]
SHEETS_API = "https://sheets.googleapis.com/v4/spreadsheets"
TIMEOUT = 6.0

# A1 ranges: all rows of the columns each tab uses.
RANGES = {
    "Activities": "Activities!A1:G",
    "Rewards": "Rewards!A1:D",
    "Timetable": "Timetable!A1:C",
    "Countdowns": "Countdowns!A1:B",
    "Settings": "Settings!A1:B",
}
# Tabs a Sheet may do without.
OPTIONAL = {BONUS: f"{BONUS}!A1:C", EGGS: f"{EGGS}!A1:A"}
OPTIONAL_RETRY_S = 3600  # how often a Sheet without them is asked again


class _Response(transport.Response):
    def __init__(self, response: httpx.Response) -> None:
        self._response = response

    @property
    def status(self) -> int:
        return self._response.status_code

    @property
    def headers(self) -> Mapping[str, str]:
        return self._response.headers

    @property
    def data(self) -> bytes:
        return self._response.content


class _AuthRequest(transport.Request):
    """Lets google-auth fetch its token through our httpx client."""

    def __init__(self, client: httpx.Client) -> None:
        self._client = client

    def __call__(self, url: str, method: str = "GET", body: Any = None,
                 headers: Mapping[str, str] | None = None, timeout: float | None = None,
                 **kwargs: Any) -> _Response:
        try:
            response = self._client.request(method, url, content=body, headers=headers,
                                            timeout=timeout or TIMEOUT)
        except httpx.HTTPError as e:
            raise auth_exceptions.TransportError(type(e).__name__) from e  # type: ignore[no-untyped-call]
        return _Response(response)


class GoogleSheetFetcher:
    def __init__(self, sheet_id: str, service_account_json: str, client: httpx.Client) -> None:
        self.sheet_id = sheet_id
        self.client = client
        self._json = service_account_json
        self._credentials: service_account.Credentials | None = None
        self._optional = dict(OPTIONAL)  # the ones the Sheet has
        self._ask_all_at = 0.0

    def _token(self) -> str:
        if self._credentials is None:
            try:
                info = json.loads(self._json)
                self._credentials = service_account.Credentials.from_service_account_info(  # type: ignore[no-untyped-call]
                    info, scopes=SCOPES)
            except Exception as e:
                raise SheetFetchError("GOOGLE_SERVICE_ACCOUNT_JSON is not a valid service account key "
                                      f"({type(e).__name__})", permanent=True) from e
        if not self._credentials.valid:
            try:
                self._credentials.refresh(_AuthRequest(self.client))
            except Exception as e:
                raise SheetFetchError(f"Google sign-in failed ({type(e).__name__})") from e
        return str(self._credentials.token)

    def fetch(self) -> Tabs:
        token = self._token()
        if len(self._optional) < len(OPTIONAL) and time.monotonic() >= self._ask_all_at:
            self._optional = dict(OPTIONAL)
        tabs = self._get(token, {**RANGES, **self._optional})
        if tabs is None and self._optional:  # one missing tab refuses the whole call: find which
            self._optional = {n: r for n, r in OPTIONAL.items() if self._get(token, {n: r}) is not None}
            self._ask_all_at = time.monotonic() + OPTIONAL_RETRY_S
            tabs = self._get(token, {**RANGES, **self._optional})
        if tabs is None:
            raise SheetFetchError("Google could not read the tabs (400). The Sheet needs the tabs "
                                  + ", ".join(RANGES) + " with exactly these names.", permanent=True)
        return tabs

    def _get(self, token: str, wanted: Mapping[str, str]) -> Tabs | None:
        """The tabs in one call, None when one of them is not there."""
        params = httpx.QueryParams({"ranges": list(wanted.values()), "valueRenderOption": "FORMATTED_VALUE",
                                    "majorDimension": "ROWS"})
        try:
            response = self.client.get(f"{SHEETS_API}/{self.sheet_id}/values:batchGet", params=params,
                                       headers={"Authorization": f"Bearer {token}"}, timeout=TIMEOUT)
        except httpx.HTTPError as e:
            raise SheetFetchError(f"Google Sheets could not be reached ({type(e).__name__})") from e
        if response.status_code == 403:
            raise SheetFetchError("Google refused the read (403). Share the Sheet with the service "
                                  "account's email as Viewer and enable the Google Sheets API.", permanent=True)
        if response.status_code == 404:
            raise SheetFetchError("The Sheet was not found (404). Check SHEET_ID.", permanent=True)
        if response.status_code == 400:
            return None
        if response.status_code != 200:
            raise SheetFetchError(f"Google Sheets answered {response.status_code}")
        try:
            ranges = response.json().get("valueRanges", [])
        except ValueError as e:
            raise SheetFetchError("Google Sheets sent an unreadable answer") from e
        tabs: Tabs = {}
        for name, value_range in zip(wanted, ranges, strict=False):
            tabs[name] = value_range.get("values", [])
        for name in wanted:
            tabs.setdefault(name, [])
        return tabs


EXPORT = "https://docs.google.com/spreadsheets/d"
# Columns each tab uses, in RANGES order.
WIDTHS = {"Activities": 7, "Rewards": 4, "Timetable": 3, "Countdowns": 2, "Settings": 2,
          BONUS: 3, EGGS: 1}


class LinkSheetFetcher:
    """SHEET_ID with no service account: the Sheet is shared by link (Viewer).

    Each tab is fetched as CSV by its gid, which gives the cells as the Sheet
    shows them, the same text values.batchGet returns with FORMATTED_VALUE.
    `gids` are the tab ids in RANGES order (SHEET_GIDS, default 0,1,2,3,4,5,6:
    right only for a Sheet with those ids). The sixth and seventh are the Bonus and Eggs
    tabs, which may be missing.
    The tabs are read at the same time: the watch keeps its radio on while it waits.
    """

    def __init__(self, sheet_id: str, gids: tuple[int, ...], client: httpx.Client) -> None:
        self.sheet_id = sheet_id
        self.gids = gids
        self.client = client

    def fetch(self) -> Tabs:
        if not len(RANGES) <= len(self.gids) <= len(RANGES) + len(OPTIONAL):
            raise SheetFetchError(f"SHEET_GIDS needs {len(RANGES)} tab ids, in the order "
                                  + ", ".join(RANGES), permanent=True)
        tabs: Tabs = {}
        with ThreadPoolExecutor(max_workers=len(self.gids)) as pool:
            reads = {name: pool.submit(self._tab, name, gid)
                     for name, gid in zip([*RANGES, *OPTIONAL], self.gids, strict=False)}
        for name, read in reads.items():
            try:
                tabs[name] = read.result()
            except SheetFetchError as e:
                # A passing failure of Eggs keeps the last good Sheet: her treats must not vanish for an hour.
                if name not in OPTIONAL or (name == EGGS and not e.permanent):
                    raise
                log.info("sheet: no %s tab: %s", name, e.reason)
        return tabs

    def _tab(self, name: str, gid: int) -> list[list[Any]]:
        url = f"{EXPORT}/{self.sheet_id}/export"
        try:
            response = self.client.get(url, params={"format": "csv", "gid": str(gid)},
                                       timeout=TIMEOUT, follow_redirects=True)
        except httpx.HTTPError as e:
            raise SheetFetchError(f"Google Sheets could not be reached ({type(e).__name__})") from e
        kind = response.headers.get("content-type", "")
        if response.status_code in (401, 403) or (response.status_code == 200 and "text/html" in kind):
            raise SheetFetchError("Google asked for a sign-in. Share the Sheet as \"Anyone with the link\", "
                                  "Viewer, or give the server a service account.", permanent=True)
        if response.status_code == 404:
            raise SheetFetchError("The Sheet was not found (404). Check SHEET_ID.", permanent=True)
        if response.status_code == 400:
            raise SheetFetchError(f"Google could not find the {name} tab (400). Check SHEET_GIDS: it lists "
                                  "the tab ids in the order " + ", ".join(RANGES) + ".", permanent=True)
        if response.status_code != 200:
            raise SheetFetchError(f"Google Sheets answered {response.status_code}")
        try:
            text = response.content.decode("utf-8-sig")
        except UnicodeDecodeError as e:
            raise SheetFetchError("Google Sheets sent an unreadable answer") from e
        width = WIDTHS[name]
        rows: list[list[Any]] = []
        for row in csv.reader(io.StringIO(text, newline="")):
            cells = row[:width]
            while cells and cells[-1] == "":
                cells.pop()
            rows.append(cells)
        while rows and not rows[-1]:
            rows.pop()
        return rows
