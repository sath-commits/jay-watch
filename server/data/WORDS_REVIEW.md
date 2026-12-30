# Word lists: please review before a child sees them

The two word lists were written by an AI model, not by a Tamil speaker or a
teacher. They need a human pass before the watch shows them to a child.

## Tamil (`words_ta.json`, 165 words)

**A fluent Tamil speaker must review this list.** It was written
conservatively (very common, concrete words in standard spellings), but
nobody who speaks Tamil has checked it yet.

Each entry has the word in Tamil script (`ta`), a simple Latin spelling (`r`)
and a one- or two-word English meaning (`en`).

Please check, for every word:

1. **Spelling** in Tamil script, as you would write it for a child.
2. **Meaning**: is the English the first meaning a child would learn?
3. **The Latin spelling**: it is a plain reading aid, not a scholarly scheme.
   Long vowels are doubled (`aa`, `ee`, `oo`), ழ is `zh`, ள and ல are both
   `l`, ண, ந and ன are all `n`, ற is `r`, and த is written `th` at the start of
   a word and `dh` or `th` inside it. Change any that read oddly to you.
4. **Register**: the list mixes spoken-friendly and written forms. Say if you
   would rather have the form your family uses.

Choices worth a second look:

| Word | Note |
|---|---|
| கருப்பு | "Black". கறுப்பு is the other common spelling |
| கோயில் | "Temple". கோவில் is as common |
| மேசை | "Table". மேஜை is also used |
| காகம் | "Crow". காக்கை is also used |
| ஆறு | "River". The same word is the number six |
| ஆடு | "Goat". The same word is the verb "dance", which is left out for that reason |
| படி | "Read". Also "step" and "study" |
| கால் | "Leg". Also "quarter" |
| குடி | "Drink". As a noun it has other meanings |
| வரை | Left out ("draw"; it also means "until") |
| சோறு | "Cooked rice". சாதம் is what many families say |
| குழந்தை | Given as "Baby". It also means "child" |
| நண்பன் | "Friend" (the male form) |
| பசு, கோழி, எலி | Given as "Cow", "Hen", "Mouse" |
| வயிறு | Given as "Tummy" |
| கரண்டி | Given as "Spoon". It is also a ladle |
| பொம்மை | Given as "Doll". It is also any toy |
| ஊர் | Given as "Town". It is also a village or one's home place |
| சூடான, குளிர் | "Hot" is an adjective form, "Cold" is a noun also used as one |
| Verbs | Given as the short command form (வா, போ, சாப்பிடு ...) |

Rules the code relies on (a test checks them):

- No word twice, and no English meaning twice. The wrong answers in the quiz
  are other words' meanings, so two words with the same meaning would make a
  wrong answer right.
- Tamil script only in `ta` (no spaces, digits or Latin letters), lowercase
  Latin letters only in `r`, meanings at most 28 characters.

The picture of each word is drawn in Noto Sans Tamil Bold with full text
shaping. Long words are drawn smaller to fit 354 x 120 pixels.

## English (`words_en.json`, 179 words)

Words that stretch a young reader a little, each with a short child-friendly
definition (at most 28 characters, so it fits a button). A quick read by a
parent or teacher is enough. Things to look for: a definition that could also
fit another word in the list, and words the child already knows well.

Spelling is American (`harbor`, `neighbor`, `rumor`, `apologize`).

## How the daily pick works

One Tamil and one English word per local date, decided by the date alone.
Each list is shuffled once per pass and walked through, so no word repeats
until the whole list has been shown, and never within 30 days.

**Editing a list changes which word falls on which day from then on**
(the schedule depends on the list's length and order). Nothing breaks, and a
day's word does not change during that day unless the server restarts with a
different list. To keep the schedule steady, review once and edit in one go.
