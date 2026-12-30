#!/usr/bin/env python3
"""Create (submit for approval) the WhatsApp template the server falls back to,
and print its status.

    WABA_ID=1234567890 WA_TOKEN=... python scripts/create_wa_template.py
    python scripts/create_wa_template.py --waba-id 1234567890 --token ... --status

The token needs the whatsapp_business_management permission. WABA_ID is the
WhatsApp Business Account id (not the phone number id).

Template text, exactly (no variables, category Utility, language en_US):

    Your child's watch has a message for you. Reply to this chat to receive it.
"""

from __future__ import annotations

import argparse
import os
import sys
from typing import Any

import httpx

GRAPH_VERSION = "v24.0"  # keep in step with app/whatsapp.py
TEMPLATE_BODY = "Your child's watch has a message for you. Reply to this chat to receive it."


def template_payload(name: str, language: str) -> dict[str, Any]:
    return {"name": name, "language": language, "category": "UTILITY",
            "components": [{"type": "BODY", "text": TEMPLATE_BODY}]}


def status(client: httpx.Client, waba_id: str, name: str) -> list[dict[str, Any]]:
    response = client.get(f"/{waba_id}/message_templates",
                          params={"name": name, "fields": "name,status,category,language,rejected_reason"})
    response.raise_for_status()
    return [t for t in response.json().get("data", []) if t.get("name") == name]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--waba-id", default=os.environ.get("WABA_ID", ""))
    parser.add_argument("--token", default=os.environ.get("WA_TOKEN", ""))
    parser.add_argument("--name", default=os.environ.get("WA_TEMPLATE", "watch_message_waiting"))
    parser.add_argument("--lang", default=os.environ.get("WA_TEMPLATE_LANG", "en_US"))
    parser.add_argument("--status", action="store_true", help="only print the template's status")
    args = parser.parse_args()
    if not args.waba_id or not args.token:
        parser.error("give --waba-id and --token (or WABA_ID and WA_TOKEN)")

    with httpx.Client(base_url=f"https://graph.facebook.com/{GRAPH_VERSION}", timeout=20.0,
                      headers={"Authorization": f"Bearer {args.token}"}) as client:
        existing = status(client, args.waba_id, args.name)
        if not existing and not args.status:
            response = client.post(f"/{args.waba_id}/message_templates", json=template_payload(args.name, args.lang))
            if response.status_code >= 300:
                error = response.json().get("error", {}) if response.content else {}
                print(f"Not created: HTTP {response.status_code}, code {error.get('code')}: "
                      f"{error.get('error_user_msg') or error.get('message')}")
                return 1
            created = response.json()
            print(f"Submitted: id {created.get('id')}, status {created.get('status')}, "
                  f"category {created.get('category')}")
            existing = status(client, args.waba_id, args.name)
        if not existing:
            print(f'No template named "{args.name}" on this account.')
            return 1
        for template in existing:
            reason = template.get("rejected_reason")
            print(f'{template["name"]} [{template.get("language")}] {template.get("category")}: '
                  f'{template.get("status")}' + (f" ({reason})" if reason and reason != "NONE" else ""))
        print(f'Text: "{TEMPLATE_BODY}"')
        return 0 if all(t.get("status") == "APPROVED" for t in existing) else 2


if __name__ == "__main__":
    sys.exit(main())
