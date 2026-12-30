# WhatsApp setup for the watch

What you need, what it costs, and the steps. The server side is written and
tested with Meta's API mocked. In real use, Meta accepted messages and then locked
the account (error 131031), so treat WhatsApp as a bonus and keep email set up.

## Can this be set up for a family? Yes

The WhatsApp Cloud API works for this. You do not need a registered company:
a personal Facebook account can make a developer app and a business
"portfolio" with just your name. 

## What you need

| Thing | Notes |
|---|---|
| A Facebook account | Yours. It owns the developer app |
| A Meta developer account | Free, at developers.facebook.com |
| A Meta app with the WhatsApp product | Type "Business". Creating it makes a test WhatsApp Business Account and a **test phone number** |
| A phone number for the watch | To start: Meta's free test number. Later, if you want: a real number |
| Both your phone numbers | Dad and Mom, the only two the server accepts |

### Is Meta's test number enough for two recipients?

Yes, to start. The test number can message up to 5 numbers that you add and
confirm by a code sent on WhatsApp. Two parents fit. It also receives your
voice notes through the webhook, which is how messages reach the watch.

Limits I know of, and how sure I am:

- The chat shows as "Test Number" with Meta's own display name. You cannot
  rename it. (Sure.)
- The temporary access token on the setup page lasts about a day. The server
  needs a permanent one from a "system user". Steps below. (Sure.)
- Some sources say the test number stops working after 90 days, others say it
  keeps working. I could not confirm either from Meta's own pages. Plan for it
  possibly needing a real number in three months.
- I am fairly sure, not certain, that the test account lets you create the one
  custom template the server uses. If Meta refuses it there, the first real
  test will show it, and the fix is the real number below.

### A real number, when you want one

Any number that can get one SMS or voice call for verification and that is
not already on WhatsApp (a prepaid SIM or a second line). Adding it needs the
business portfolio to have a display name approved by Meta, e.g. "Family
watch". Business verification is not needed at this volume.

## Fees for US numbers

Meta has billed per message since July 2025. Numbers below are from pricing
write-ups, not from Meta's rate card page, which I could not open. Check the
rate card in WhatsApp Manager before relying on them.

| Message | When the watch uses it | Cost to a US number |
|---|---|---|
| Free-form message inside the 24 hour window | Almost always: a ticket was bought, the must-do deadline passed, a voice note from your child, as long as that parent wrote to the watch number in the last 24 hours | Free |
| Utility template | Only when that parent has not written in 24 hours: one "the watch has a message for you" ping, at most once per 6 hours per parent | About $0.0034 each (one source says $0.006) |
| Your voice notes to the watch | Always | Free |
| Marketing template | Never. Meta does not deliver these to US numbers at all | n/a |

Worst case, both of you never write first and get four pings a day each:
8 x 30 x $0.006 = about $1.44 a month. Realistic use is a few cents a month
or zero, because replying to a ping reopens the free window for 24 hours.

Meta asks for a payment card on the WhatsApp Business Account before it sends
paid templates from a real number. The test number sends without one.

## Steps

1. **Developer account**: go to developers.facebook.com, log in, "Get
   started", confirm your phone and email.
2. **App**: My Apps > Create App > use case "Other" > type "Business" > name
   it "Kids watch". When asked for a business portfolio, create one with
   your name.
3. **WhatsApp product**: in the app's dashboard, add "WhatsApp". Open
   WhatsApp > API Setup. You now see the test number, its **Phone number ID**
   and the **WhatsApp Business Account ID**.
4. **Recipients**: on the same page, under "To", add your number and Mom's.
   Each gets a code on WhatsApp to confirm.
5. **Permanent token**: business.facebook.com > Settings > Users > System
   users > Add (role Admin). Assign it the app (full control) and the WhatsApp
   account (full control). "Generate token", pick the app, expiry "Never",
   permissions `whatsapp_business_messaging` and
   `whatsapp_business_management`. Copy it once.
6. **App secret**: app dashboard > App settings > Basic > App secret > Show.
7. **Railway variables** on the `jay-watch` service (never in chat or git):

   | Variable | Value |
   |---|---|
   | `WA_TOKEN` | the permanent token from step 5 |
   | `WA_PHONE_ID` | Phone number ID from step 3 |
   | `WA_APP_SECRET` | from step 6 |
   | `PARENT1_PHONE` | your number, digits only with country code, e.g. `14155550101` |
   | `PARENT2_PHONE` | Mom's number, same form |

   Also set `WA_VERIFY_TOKEN` to any long random text you make up.
8. **Webhook**: WhatsApp > Configuration > Webhook > Edit. Callback URL
   `https://YOUR-SERVER.up.railway.app/wa/webhook`. Verify token:
   copy the value of `WA_VERIFY_TOKEN` from Railway's Variables tab. After it
   verifies, subscribe to the **messages** field.
9. **Template**: run `server/scripts/create_wa_template.py` as
   the server README shows. It submits "Your child's watch has a message for you.
   Reply to this chat to receive it." as a Utility template. Approval usually
   takes minutes. If Meta files it under Marketing, change the wording and
   submit it again.
10. **First test**: each of you sends "hi" to the test number. That opens the
    24 hour window. Then send a voice note and it should reach the watch at
    its next sync.

## What to test

- A voice note from each of you reaches the watch, and one from the watch
  reaches each of you as a voice note
- A message from any other number is ignored
- A ticket purchase and the must-do deadline each produce one message
- With the 24 hour window closed, the template ping arrives and a reply
  releases the waiting messages in order
