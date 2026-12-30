#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Writes w_jay_art.h: Jay's shapes, after a hand-drawn design, as polygons.

The paths are those of the original drawing (SVG, 1060 x 1020). Curves
are cut into straight pieces no more than TOL units off. Run it after changing
a path:  python3 gen_jay.py > w_jay_art.h
"""
import math
import re

TOL = 1.2
Pt = tuple[float, float]


def flat(d: str) -> list[list[Pt]]:
    tok = re.findall(r"[MLCZ]|-?\d+(?:\.\d+)?", d)
    out: list[list[Pt]] = []
    i, cmd = 0, ""
    while i < len(tok):
        if tok[i].isalpha():
            cmd, i = tok[i], i + 1
            if cmd == "Z":
                continue
        n = 6 if cmd == "C" else 2
        v = [float(t) for t in tok[i:i + n]]
        i += n
        if cmd == "M":
            out.append([(v[0], v[1])])
            cmd = "L"
        elif cmd == "L":
            out[-1].append((v[0], v[1]))
        else:
            p0 = out[-1][-1]
            p = [p0, (v[0], v[1]), (v[2], v[3]), (v[4], v[5])]
            bend = max(math.dist(p[0], p[1]) + math.dist(p[1], p[2]) + math.dist(p[2], p[3]) - math.dist(p[0], p[3]), 0)
            dd = max(math.hypot(p[k][0] - 2 * p[k + 1][0] + p[k + 2][0], p[k][1] - 2 * p[k + 1][1] + p[k + 2][1])
                     for k in (0, 1))
            steps = 1 if bend < 0.5 else max(2, math.ceil(math.sqrt(0.75 * dd / TOL)))
            for s in range(1, steps + 1):
                t = s / steps
                a, b, c, e = (1 - t) ** 3, 3 * t * (1 - t) ** 2, 3 * t * t * (1 - t), t ** 3
                out[-1].append((a * p[0][0] + b * p[1][0] + c * p[2][0] + e * p[3][0],
                                a * p[0][1] + b * p[1][1] + c * p[2][1] + e * p[3][1]))
    return out


def emit(name: str, colour: str, d: str, width: int = 0, fn=lambda p: p) -> None:
    """One part per subpath. width 0 fills it, more strokes it."""
    for k, pts in enumerate(flat(d)):
        pts = [fn(p) for p in pts]
        if not width and pts[0] == pts[-1]:
            pts.pop()
        body = ", ".join(f"{round(x)}, {round(y)}" for x, y in pts)
        print(f"static const int16_t {name}_{k}_XY[] = {{{body}}};")
        table.append((name, f"{{{name}_{k}_XY, {len(pts)}, {colour}, {width}}}"))


table: list[tuple[str, str]] = []


def group(name: str) -> None:
    rows = [t for n, t in table if n.startswith(name)]
    table.clear()
    print(f"static const part_t {name}[] = {{{', '.join(rows)}}};\n")


def foot(x: float, m: float):
    return lambda p: (x + m * p[0], 875 + p[1])


def hat(p: Pt) -> Pt:
    a = math.radians(-7)
    return (530 + p[0] * math.cos(a) - p[1] * math.sin(a), 150 + p[0] * math.sin(a) + p[1] * math.cos(a))


print("/* SPDX-License-Identifier: Apache-2.0 */")
print("/* Made by gen_jay.py: change that, not this. */")
print("/* clang-format off */\n")

emit("TAIL_A", "K_DARK", "M690 745 L800 767 C870 770 995 790 994 850 C990 920 900 955 850 950 C770 945 700 890 660 835Z")
emit("TAIL_B", "K_WING", "M795 765 C780 810 740 850 690 862 L732 902 C800 880 850 830 870 775Z")
emit("TAIL_C", "K_PALE", "M870 775 C850 830 800 880 732 902 L780 935 C850 910 910 850 922 787Z")
group("TAIL")
for n, x, m in (("FOOT_L", 445, 1), ("FOOT_R", 595, -1)):
    emit(n + "_A", "K_BEAK", "M17 4 L-17 -4 L-31 48 L3 56Z", 0, foot(x, m))
    emit(n + "_B", "K_BEAK", "M-25 42 C-70 36 -118 44 -118 74 C-118 92 -98 94 -84 92 C-78 106 -50 106 -30 98 "
         "C0 86 32 88 34 66 C34 48 4 48 -25 42Z", 0, foot(x, m))
    emit(n + "_C", "K_LEG", "M-84 90 C-80 72 -66 64 -46 62", 6, foot(x, m))
    group(n)
emit("BODY_A", "K_HI", "M375 540 C320 590 291 650 291 720 C291 830 400 886 510 886 C620 886 698 830 698 745 "
     "C698 690 650 640 632 575Z")
emit("BODY_B", "K_CREAM", "M428 550 C380 610 358 660 358 720 C358 800 410 866 500 866 C580 866 620 820 620 755 "
     "C620 700 590 630 560 570Z")
group("BODY")
emit("OPEN_L_A", "K_CREAM", "M60 510 C22 560 45 645 142 662 C130 725 190 770 300 752 L330 520Z")
emit("OPEN_L_B", "K_WING", "M84 370 C40 370 15 420 30 460 C45 510 90 540 138 557 C92 570 100 640 213 657 "
     "C178 680 195 735 296 727 L385 560 L300 505 C220 460 150 370 84 370Z")
group("OPEN_L")
emit("OPEN_R_A", "K_CREAM", "M978 555 C1008 610 980 695 877 697 C880 745 820 775 685 745 L690 580Z")
emit("OPEN_R_B", "K_WING", "M975 417 C1020 417 1040 470 1020 510 C1000 560 950 580 895 594 C935 602 930 675 795 677 "
     "C825 700 800 748 692 715 L625 575 L815 510 C870 475 910 417 975 417Z")
group("OPEN_R")
emit("FOLD_L_A", "K_CREAM", "M352 580 C276 640 246 720 262 812 C300 818 350 780 366 720Z")
emit("FOLD_L_B", "K_WING", "M378 545 C290 590 244 680 254 772 C272 780 288 772 296 758 C304 782 330 774 338 744 "
     "C372 700 392 620 378 545Z")
group("FOLD_L")
emit("FOLD_R_A", "K_CREAM", "M650 590 C730 650 752 730 734 822 C696 826 650 790 634 730Z")
emit("FOLD_R_B", "K_WING", "M622 560 C714 600 756 690 744 782 C726 790 710 782 702 768 C694 792 668 784 660 754 "
     "C626 710 608 636 622 560Z")
group("FOLD_R")
emit("CREST_A", "K_DARK", "M755 32 C800 20 822 80 790 134 L720 160Z")
emit("CREST_B", "K_DARK", "M780 130 C812 112 842 122 834 168 C828 205 815 232 796 256 L740 215Z")
emit("CREST_C", "K_HI", "M762 32 C690 75 600 80 530 100 C440 130 390 170 340 220 L300 420 L760 560 "
     "C845 470 850 400 843 350 C830 270 800 240 757 205 C778 190 788 165 785 135 C765 135 735 140 708 138 "
     "C750 115 770 75 762 32Z")
group("CREST")
# Under a beanie or the wizard's hat: the same head without the crest.
emit("BARE", "K_HI", "M340 220 C390 160 460 110 560 105 C680 105 760 160 805 240 C850 310 855 450 760 560 L300 420Z")
group("BARE")
emit("FACE_A", "K_MASK", "M385 175 C450 145 530 170 548 235 C610 190 720 200 775 265 C820 320 845 370 845 410 "
     "C845 470 820 515 765 540 C700 570 500 570 430 555 C330 525 226 480 226 385 C226 330 290 260 385 175Z")
emit("FACE_B", "K_CREAM", "M430 204 C480 204 510 250 504 300 C500 330 490 345 480 355 L565 380 "
     "C575 310 620 265 680 265 C750 265 797 320 797 385 C797 430 785 455 765 472 C785 490 785 515 765 535 "
     "C720 570 640 590 560 588 L427 566 C340 535 270 490 255 430 C248 390 265 370 292 362 C280 310 300 270 340 235 "
     "C370 212 400 204 430 204Z")
group("FACE")
emit("EYES_GLAD", "K_EYE", "M334 331 C350 270 440 265 450 349 M616 396 C640 340 730 345 736 426", 27)
group("EYES_GLAD")
emit("EYES_SHUT", "K_EYE", "M340 306 C352 356 432 368 450 324 M616 372 C632 424 712 430 732 390", 22)
group("EYES_SHUT")
emit("BEAK_A", "K_BEAK", "M455 380 C472 330 548 336 581 410 C566 446 530 462 506 456 C478 448 458 418 455 380Z")
emit("BEAK_B", "K_LEG", "M468 394 C500 414 540 420 569 416", 8)
group("BEAK")
emit("WIDE_A", "K_BEAK", "M457 375 C475 330 545 335 579 408 C575 450 540 500 503 498 C468 494 468 430 466 380Z")
emit("WIDE_B", "K_MOUTH", "M466 380 L570 411 C558 445 545 468 528 474 C500 482 486 465 480 440 C472 415 468 400 466 380Z")
emit("WIDE_C", "K_TONGUE", "M484 452 C500 426 540 424 550 440 C542 460 534 471 526 474 C502 482 490 468 484 452Z")
group("WIDE")
emit("CHEER", "K_BEAK", "M124 243 L178 258 M174 160 L214 206 M252 126 L262 172", 42)
group("CHEER")

emit("HAT_PARTY_A", "K_PINK", "M-105 14 L105 14 L0 -200Z", 0, hat)
emit("HAT_PARTY_B", "K_WHITE", "M-78 -34 L78 -34 M-46 -100 L46 -100", 20, hat)
emit("HAT_PARTY_C", "K_AMBER", "M0 -200 L0 -201", 60, hat)
group("HAT_PARTY")
emit("HAT_CROWN_A", "K_AMBER", "M-140 24 L-156 -110 L-76 -46 L0 -140 L76 -46 L156 -110 L140 24Z", 0, hat)
emit("HAT_CROWN_B", "K_CORAL", "M0 -26 L0 -27", 44, hat)
emit("HAT_CROWN_C", "K_BLUE", "M-88 -12 L-88 -13 M88 -12 L88 -13", 30, hat)
group("HAT_CROWN")
emit("HAT_BEANIE_A", "K_CORAL", "M-205 60 C-215 -140 -90 -170 10 -170 C120 -170 245 -120 235 70Z", 0, hat)
emit("HAT_BEANIE_B", "K_WHITE", "M-205 60 C-80 20 100 20 235 74", 52, hat)
emit("HAT_BEANIE_C", "K_WHITE", "M10 -182 L10 -183", 78, hat)
group("HAT_BEANIE")
emit("HAT_WIZARD_A", "K_HAT", "M-170 40 C-130 -60 -90 -170 -20 -240 C40 -290 110 -280 170 -210 C110 -220 90 -200 100 -150 "
     "C120 -80 170 -10 200 50Z", 0, hat)
emit("HAT_WIZARD_B", "K_GOLD", "M-138 -10 C-60 -34 80 -34 160 -4", 34, hat)
emit("HAT_WIZARD_C", "K_BRIM", "M-270 66 C-120 14 140 14 300 84", 46, hat)
emit("HAT_WIZARD_D", "K_GOLD", "M10 -120 L10 -121", 34, hat)
group("HAT_WIZARD")
emit("SCARF_A", "K_RED", "M640 610 C690 660 700 720 690 790", 62)
emit("SCARF_B", "K_GOLD", "M664 712 L722 702", 24)
emit("SCARF_C", "K_RED", "M330 520 C400 610 600 640 730 570", 70)
emit("SCARF_D", "K_GOLD", "M412 556 L388 606 M536 580 L532 640 M650 570 L672 622", 24)
group("SCARF")
emit("GLASSES", "K_EYE", "M476 312 C476 412 328 412 328 312 C328 212 476 212 476 312 "
     "M746 372 C746 472 598 472 598 372 C598 272 746 272 746 372 M475 326 L600 356", 13)
group("GLASSES")
# The clock's little pictures, 48 x 48 (times 10).
emit("WALKER_A", "K_SKY", "M220 170 L180 290 L260 370 L240 480 M180 290 L100 470 M220 170 L110 220 L90 300 "
     "M220 170 L290 260 L360 270", 65)
emit("WALKER_B", "K_SKY", "M250 65 L250 66", 110)
group("WALKER")


def nut(p: Pt) -> Pt:
    a = math.radians(38)
    x, y = p[0] - 200, p[1] - 200
    return (200 + x * math.cos(a) - y * math.sin(a), 200 + x * math.sin(a) + y * math.cos(a))


emit("NUT_A", "K_NUT", "M200 0 C300 0 330 90 300 170 C280 210 280 220 310 270 C350 370 290 440 200 440 "
     "C110 440 50 370 90 270 C120 220 120 210 100 170 C70 90 100 0 200 0Z", 0, nut)
emit("NUT_B", "K_NUTDOT", "M170 90 L170 91 M240 120 L240 121 M160 300 L160 301 M230 340 L230 341 M250 270 L250 271", 34, nut)
group("NUT")
