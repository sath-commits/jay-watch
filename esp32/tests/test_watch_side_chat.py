# SPDX-License-Identifier: Apache-2.0
"""The watch's side chat (CONFIG_WATCH_APP): the production request heads and the
late subscription, cut out of muse_chat_session.cpp with the transport stubbed."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
CHAT = 'ad175a7c-0206-4c4a-a1d1-0123456789ab'


def function(source, start):
    at = source.index(start)
    return source[at:source.index('\n}\n', at) + 3]


class SideChat(unittest.TestCase):
    def test_side_chat(self):
        source = (ROOT / 'components/muse/muse_chat_session.cpp').read_text()
        side = source[source.index('#define SUB_AGAIN_US'):source.index('#if CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS\n/* TLS session')]
        note = function(source, 'static bool open_note(void)\n{')
        end = source.index('    case K_SUB:\n#if CONFIG_WATCH_APP')
        ended = source[end:source.index('    case K_DICT:', end)]
        code = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#define CONFIG_WATCH_APP 1
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#include "muse_chat_priv.h"
#define MIC_RATE 16000
enum kind_t { K_NONE, K_SUB, K_CHAT };
struct stream_t { kind_t kind; int64_t id; int status; };
static struct { int64_t sub_id; char chat[40]; bool sub_missing, chat_made; int sub_tries; int64_t sub_next_us; } s_conn;
static struct { int64_t chat_id; size_t body_sent, note_len; uint8_t note[64]; } s_turn;
static int64_t s_last_seq, s_last_row_seq, clock_us = 1;
static int64_t now_us() { return clock_us; }
static const char *want = "";
static const char *muse_watch_chat() { return want; }
static std::string sent, subscribed;
static int subs;
static int64_t open_stream(kind_t kind, const char *, const char *, const char *, const char *, const char *body, bool) {
    if (kind == K_SUB) { subs++; subscribed = body; }
    return 7;
}
static bool send_body(int64_t, const uint8_t *d, size_t n, bool) { sent.append((const char *)d, n); return true; }
static void close_stream(stream_t *s) { s->kind = K_NONE; }
void muse_hatch_wav_header(uint8_t *, uint32_t) {}
#if CONFIG_WATCH_APP
''' + side + note + r'''
static bool stream_end(stream_t *s) {
    switch (s->kind) {
''' + ended + r'''    default: return true;
    }
}
int main() {
    /* the main chat: as ever */
    assert(open_subscription() && subscribed == "{}" && open_note() && sent == MUSE_HATCH_NOTE_HEAD);
    assert(s_turn.body_sent == sent.size());
    stream_t gone{K_SUB, 7, 404};
    assert(!stream_end(&gone));
    printf("%s\"}]}\n", sent.c_str());
    /* the side chat, not made yet */
    strcpy(s_conn.chat, "CHAT");
    sent.clear();
    assert(open_subscription() && open_note() && s_turn.body_sent == sent.size());
    printf("%s\n%s\"}]}\n", subscribed.c_str(), sent.c_str());
    subs = 0;
    stream_t none{K_SUB, 7, 404};
    assert(stream_end(&none) && s_conn.sub_missing);
    clock_us += 60000000;
    assert(side_chat_poll() && subs == 0);     /* nothing to follow before a message is in */
    s_conn.chat_made = true;
    assert(side_chat_poll() && subs == 1 && !s_conn.sub_missing);
    assert(side_chat_poll() && subs == 1);
    int tries = 1;
    for (;; tries++) {                          /* still 404: again, spaced, and not for ever */
        stream_t again{K_SUB, 7, 404};
        assert(stream_end(&again) && side_chat_poll() && subs == tries);
        clock_us += SUB_AGAIN_US;
        if (!side_chat_poll()) break;
    }
    assert(tries == SUB_TRIES);
    stream_t refused{K_SUB, 7, 500};
    assert(!stream_end(&refused));
    /* the Sheet moves it, but a flicker does not */
    want = "CHAT";
    assert(!side_chat_moved());
    want = "";
    assert(!side_chat_moved());
    clock_us += CHAT_MOVED_US / 2;
    want = "CHAT";
    assert(!side_chat_moved());
    want = "";
    assert(!side_chat_moved());
    clock_us += CHAT_MOVED_US;
    assert(side_chat_moved());
}
'''.replace('CHAT")', CHAT + '")').replace('"CHAT"', '"' + CHAT + '"')
        with tempfile.TemporaryDirectory() as tmp:
            src, exe = Path(tmp) / 't.cpp', Path(tmp) / 't'
            src.write_text(code)
            subprocess.run(['g++', '-std=c++17', '-Wall', '-Wno-unused', '-fsanitize=address,undefined',
                            '-I', str(ROOT / 'components/muse'), str(src), '-o', str(exe)], check=True)
            main, sub, side_note = subprocess.run([str(exe)], check=True, capture_output=True,
                                                  text=True).stdout.splitlines()
        self.assertNotIn('session_id', json.loads(main))
        self.assertEqual(json.loads(sub), {'session_id': CHAT})
        note = json.loads(side_note)
        self.assertEqual(note.pop('session_id'), CHAT)
        self.assertEqual(note, json.loads(main))


if __name__ == '__main__':
    unittest.main()
