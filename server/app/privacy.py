"""The public page Meta asks for before a WhatsApp app can be published.

It names nobody: anyone can open it. Keep it true to scheduler.cleanup() and
whatsapp.py when what is stored changes.
"""

PAGE = """<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><title>Family watch: privacy</title>
<meta name="viewport" content="width=device-width,initial-scale=1"><meta name="robots" content="noindex">
<style>:root{color-scheme:light dark}body{font:17px/1.55 system-ui,sans-serif;max-width:640px;margin:0 auto;padding:32px 20px}
h1{line-height:1.15}h2{font-size:20px;margin-top:28px}</style></head><body>
<h1>Family watch: privacy policy</h1>
<p>This is a private, non-commercial project of one family. It carries voice notes and short alerts between
two parents on WhatsApp and their child's watch. It is not offered to anyone else.</p>
<h2>What is kept</h2>
<ul>
<li>The two parents' phone numbers, to know who may write to the watch.</li>
<li>Voice notes from the parents, for about 30 days, then deleted once the watch has them.</li>
<li>Voice notes from the watch, for about 7 days, then they are deleted.</li>
<li>The text of alerts sent to the parents, and when a parent last wrote.</li>
</ul>
<p>The text of messages a parent types is not kept. Messages from any other number are ignored and not kept.</p>
<h2>Who sees it</h2>
<p>Only the family. Messages travel through WhatsApp (Meta), or by email when WhatsApp is not
working, and the data is stored on a server rented from a
hosting company. Nothing is sold, shared for advertising or used for tracking.</p>
<h2 id="delete">Deleting your data</h2>
<p>Only the two parents have data here. To have it deleted, ask the parent who runs the watch. They erase your
number, voice notes and alerts from the server. You can also stop at any time by blocking the number in WhatsApp.</p>
</body></html>
"""
