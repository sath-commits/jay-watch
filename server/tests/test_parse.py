from datetime import date

import pytest

from app.parse import cell_str, parse_date, parse_day, parse_days, parse_int, parse_time


@pytest.mark.parametrize("text,minutes", [
    ("17:00", 1020), ("5:00 PM", 1020), ("5pm", 1020), ("5 PM", 1020), ("5:00pm", 1020),
    ("5:00:00 PM", 1020), ("05:00", 300), ("5:30 a.m.", 330), ("12am", 0), ("12:00 AM", 0),
    ("12pm", 720), ("12:15 PM", 735), ("0:05", 5), ("23:59", 1439), ("7.15 pm", 1155),
    ("noon", 720), ("Midnight", 0), ("  8:30 AM  ", 510),
])
def test_time_variants(text: str, minutes: int) -> None:
    assert parse_time(text) == minutes


def test_time_blank_is_none_and_serial_fraction_works() -> None:
    assert parse_time("") is None
    assert parse_time(None) is None
    assert parse_time(0.75) == 1080  # an unformatted Sheets time


@pytest.mark.parametrize("text", ["25:00", "5", "17", "13pm", "0pm", "5:60", "soon", "5:00 XM", "17:00:00:00"])
def test_bad_times(text: str) -> None:
    with pytest.raises(ValueError):
        parse_time(text)


@pytest.mark.parametrize("text,mask", [
    ("", 127), ("Every day", 127), ("everyday", 127), ("Daily", 127),
    ("Weekdays", 31), ("Weekend", 96), ("weekends", 96),
    ("Mon, Wed, Fri", 0b0010101), ("Mon-Fri", 31), ("Monday to Friday", 31),
    ("Sat-Mon", 0b1100001), ("Tue", 2), ("Tuesday, Thursday", 0b0001010),
    ("Mon Wed Fri", 0b0010101), ("Sat and Sun", 96), ("Weekdays, Sat", 63), ("Mon\u2013Wed", 7),
    ("Thurs", 8), ("Sundays", 64),
])
def test_day_sets(text: str, mask: int) -> None:
    assert parse_days(text) == mask


@pytest.mark.parametrize("text", ["Funday", "Mon-Fry", "Mo", "1,2,3", ","])
def test_bad_day_sets(text: str) -> None:
    with pytest.raises(ValueError):
        parse_days(text)


def test_single_day() -> None:
    assert parse_day("Monday") == 0
    assert parse_day("sun") == 6
    with pytest.raises(ValueError):
        parse_day("Weekdays")


@pytest.mark.parametrize("text", ["2027-05-01", "5/1/2027", "05/01/2027", "5/1/27", "May 1, 2027",
                                  "May 1 2027", "1 May 2027", "1-May-2027", "2027/5/1", "May 1st, 2027"])
def test_date_variants(text: str) -> None:
    assert parse_date(text) == date(2027, 5, 1)


def test_date_serial_and_bad_dates() -> None:
    assert parse_date(46508) == date(2027, 5, 1)
    for text in ["", "2027-02-30", "13/40/2027", "soon", "22/3"]:
        with pytest.raises(ValueError):
            parse_date(text)


def test_whole_numbers_from_strings_and_numbers() -> None:
    assert parse_int("20") == 20
    assert parse_int(20) == 20
    assert parse_int(20.0) == 20
    assert parse_int("20.0") == 20
    assert parse_int("-3") == -3
    assert parse_int("") is None
    for bad in ["20.5", 20.5, "twenty", "1e3", True]:
        with pytest.raises(ValueError):
            parse_int(bad)


def test_cell_text() -> None:
    assert cell_str(15.0) == "15"
    assert cell_str("  Piano\u00a0 lesson ") == "Piano lesson"
    assert cell_str(None) == ""
