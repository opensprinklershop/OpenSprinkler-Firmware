#!/usr/bin/env python3
"""Erzeugt die Prüfunterlage "SMT100 – Substrat-Umrechnung" als PDF.

Gleiche Formeln und Parameter wie substrate_model.h (Firmware). Ausgabe:
    python3 tools/mk_substrate_pdf.py [ausgabe.pdf] [--csv tabelle.csv]
Standard: docs/as_api_docs/SMT100_Substrat_VWC.pdf
"""
import csv
import math
import sys
from datetime import date

from reportlab.lib import colors
from reportlab.lib.enums import TA_LEFT
from reportlab.lib.pagesizes import A4, landscape
from reportlab.lib.styles import ParagraphStyle, getSampleStyleSheet
from reportlab.lib.units import mm
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.platypus import (KeepTogether, PageBreak, Paragraph, SimpleDocTemplate,
                                Spacer, Table, TableStyle)

# ---------------------------------------------------------------------------
# Modell (identisch zu substrate_model.h)
# ---------------------------------------------------------------------------
# id, Name, Porosität phi, eps Feststoff
SUBSTRATES = [
    (1, "Torf", 0.92, 2.5),
    (2, "Kokos", 0.94, 2.5),
    (3, "Rinde", 0.80, 2.5),
    (4, "Perlite", 0.65, 3.5),
    (5, "Steinwolle", 0.95, 5.0),
    (6, "Living Soil", 0.65, 3.5),
    (7, "Grow-Erde", 0.85, 3.0),
    (8, "Blumenerde", 0.80, 3.0),
    (9, "Sand", 0.38, 4.7),
    (10, "Bims", 0.70, 5.0),
    (11, "Blähton", 0.50, 5.0),
]


def eps_water(t):
    t = min(max(t, 0.0), 60.0)
    return 87.740 - 0.40008 * t + 9.398e-4 * t * t - 1.410e-6 * t ** 3


def eps_dry(phi, es):
    s = (1.0 - phi) * math.sqrt(es) + phi
    return s * s


def topp(e):
    th = -5.3e-2 + 2.92e-2 * e - 5.5e-4 * e * e + 4.3e-6 * e ** 3
    return min(max(th * 100.0, 0.0), 100.0)


def crim(e, t, phi, es):
    ed = eps_dry(phi, es)
    th = (math.sqrt(max(e, 1.0)) - math.sqrt(ed)) / (math.sqrt(eps_water(t)) - 1.0)
    return min(max(th, 0.0), phi) * 100.0


EPS_ROWS = [1.5, 2, 2.5, 3, 4, 5, 6, 7, 8, 10, 12, 15, 18, 20, 25, 30, 35, 40, 45, 50, 60, 70, 80]


def fmt(v, d=1):
    return ("%." + str(d) + "f") % v


def dez(v, d=1):
    return fmt(v, d).replace(".", ",")


# ---------------------------------------------------------------------------
# PDF
# ---------------------------------------------------------------------------
def build(out_pdf, out_csv=None):
    pdfmetrics.registerFont(TTFont("DejaVu", "/usr/share/fonts/truetype/DejaVuSans.ttf"))
    pdfmetrics.registerFont(TTFont("DejaVu-Bold", "/usr/share/fonts/truetype/DejaVuSans-Bold.ttf"))
    pdfmetrics.registerFontFamily("DejaVu", normal="DejaVu", bold="DejaVu-Bold")

    ss = getSampleStyleSheet()
    body = ParagraphStyle("body", parent=ss["Normal"], fontName="DejaVu", fontSize=9, leading=12.5, alignment=TA_LEFT)
    small = ParagraphStyle("small", parent=body, fontSize=7.5, leading=10, textColor=colors.HexColor("#444444"))
    h1 = ParagraphStyle("h1", parent=body, fontName="DejaVu-Bold", fontSize=15, leading=19, spaceAfter=4)
    h2 = ParagraphStyle("h2", parent=body, fontName="DejaVu-Bold", fontSize=11, leading=14, spaceBefore=8, spaceAfter=4)
    formula = ParagraphStyle("formula", parent=body, leftIndent=8 * mm, spaceBefore=2, spaceAfter=2)
    cell = ParagraphStyle("cell", parent=body, fontSize=7.5, leading=9.5)
    cellb = ParagraphStyle("cellb", parent=cell, fontName="DejaVu-Bold")
    hdrs = ParagraphStyle("hdrs", parent=cellb, fontSize=7, leading=8.5)

    page = landscape(A4)
    doc = SimpleDocTemplate(out_pdf, pagesize=page, leftMargin=15 * mm, rightMargin=15 * mm,
                            topMargin=14 * mm, bottomMargin=14 * mm,
                            title="SMT100 – Umrechnung der Permittivität in den Wassergehalt von Substraten",
                            author="OpenSprinklerShop", subject="Prüfunterlage für TRUEBNER GmbH")
    grid = colors.HexColor("#b0b7bf")
    head_bg = colors.HexColor("#e4e9ee")
    topp_bg = colors.HexColor("#fff4d6")

    def footer(canv, d):
        canv.saveState()
        canv.setFont("DejaVu", 7)
        canv.setFillColor(colors.HexColor("#666666"))
        canv.drawString(15 * mm, 8 * mm, "OpenSprinklerShop · SMT100 Substrat-Umrechnung · Stand %s · Firmware OpenSprinkler 2.4.0 (substrate_model.h)"
                        % date.today().strftime("%d.%m.%Y"))
        canv.drawRightString(page[0] - 15 * mm, 8 * mm, "Seite %d" % d.page)
        canv.restoreState()

    st = []
    st.append(Paragraph("SMT100: Umrechnung der Permittivität in den Wassergehalt von Substraten", h1))
    st.append(Paragraph("Prüfunterlage für die TRUEBNER GmbH · OpenSprinklerShop, Stefan Schmaltz · Stand %s"
                        % date.today().strftime("%d.%m.%Y"), small))
    st.append(Spacer(1, 4 * mm))

    st.append(Paragraph("1. Anlass und Bitte", h2))
    st.append(Paragraph(
        "Die OpenSprinkler-Firmware nutzt den SMT100 über RS485/Modbus auch für <b>Crop Steering</b> in Gewächshaus- und "
        "Topfkulturen. Der VWC-Wert des SMT100 ist nach unserem Verständnis für Mineralböden kalibriert (Topp-Gleichung); "
        "in organischen und anorganischen Substraten (Torf, Kokos, Steinwolle …) liegt er im feuchten Bereich deutlich zu "
        "niedrig. Wir rechnen deshalb die Permittivität des SMT100 (Register Permittivität, ε) mit einem "
        "Mischmodell in den Wassergehalt des gewählten Substrats um. Wir bitten Sie, Methode, Parameter und die "
        "Tabellenwerte zu prüfen und uns Korrekturen oder eigene Substrat-Kalibrierungen mitzuteilen. Die Fragen stehen in Abschnitt 6.",
        body))

    st.append(Paragraph("2. Rechenweg", h2))
    st.append(Paragraph("<b>Mineralboden (Werkskalibrierung, Referenz):</b> Topp et al. (1980)", body))
    st.append(Paragraph("θ = −5,3·10<super>−2</super> + 2,92·10<super>−2</super>·ε − 5,5·10<super>−4</super>·ε<super>2</super>"
                        " + 4,3·10<super>−6</super>·ε<super>3</super>  (in m³/m³, begrenzt auf 0 … 1)", formula))
    st.append(Paragraph("Kontrolle am Prüfstand: SMT100 meldet ε = 6,24 und VWC = 10,9 %%; Topp(6,24) = %s %%."
                        % dez(topp(6.24), 2), body))
    st.append(Paragraph("<b>Substrate:</b> Dreiphasen-Mischmodell CRIM (Complex Refractive Index Model, Roth et al. 1990) mit Luft ε<sub>a</sub> = 1:", body))
    st.append(Paragraph("√ε = θ·√ε<sub>w</sub>(T) + (1 − φ)·√ε<sub>s</sub> + (φ − θ)·1", formula))
    st.append(Paragraph("⇒ θ = (√ε − √ε<sub>tr</sub>) / (√ε<sub>w</sub>(T) − 1),  √ε<sub>tr</sub> = (1 − φ)·√ε<sub>s</sub> + φ,"
                        "  begrenzt auf 0 … φ", formula))
    st.append(Paragraph("ε<sub>w</sub>(T) = 87,740 − 0,40008·T + 9,398·10<super>−4</super>·T<super>2</super> − 1,410·10<super>−6</super>·T<super>3</super>"
                        "  (Malmberg &amp; Maryott 1956; T in °C, 0 … 60 °C; 80,10 bei 20 °C)", formula))
    st.append(Paragraph(
        "φ = wasserzugängliche Porosität (zugleich Obergrenze von θ), ε<sub>s</sub> = Permittivität der Festphase, ε<sub>tr</sub> = "
        "Permittivität des trockenen Substrats. Die Steigung hängt nur vom Wasser ab; das Substrat geht allein über ε<sub>tr</sub> "
        "und φ ein. Die Temperatur kommt optional aus dem Temperaturkanal des SMT100, sonst gilt 20 °C. "
        "Benutzerdefiniert: ε<sub>tr</sub> wird im trockenen Substrat gemessen, φ aus dem Datenblatt eingetragen. "
        "Registerwerte (ε·100, je nach Schnittstelle) werden ab 100 durch 100 geteilt.", body))

    # Parameter
    st.append(PageBreak())
    st.append(Paragraph("3. Parameter der Voreinstellungen (Richtwerte)", h2))
    rows = [[Paragraph(x, cellb) for x in ["Nr.", "Substrat", "Porosität φ", "ε Festphase ε<sub>s</sub>",
                                            "ε trocken ε<sub>tr</sub>", "VWC max.", "VWC bei ε = 20, 20 °C", "Topp bei ε = 20"]]]
    for sid, name, phi, es in SUBSTRATES:
        rows.append([str(sid), name, dez(phi * 100, 0) + " %", dez(es, 1), dez(eps_dry(phi, es), 2),
                     dez(phi * 100, 0) + " %", dez(crim(20, 20, phi, es)) + " %", dez(topp(20)) + " %"])
    t = Table(rows, colWidths=[12 * mm, 32 * mm, 24 * mm, 30 * mm, 30 * mm, 22 * mm, 38 * mm, 30 * mm], repeatRows=1)
    t.setStyle(TableStyle([
        ("FONT", (0, 1), (-1, -1), "DejaVu", 8), ("GRID", (0, 0), (-1, -1), 0.4, grid),
        ("BACKGROUND", (0, 0), (-1, 0), head_bg), ("ALIGN", (2, 1), (-1, -1), "RIGHT"),
        ("ALIGN", (0, 1), (0, -1), "CENTER"), ("VALIGN", (0, 0), (-1, -1), "MIDDLE"),
        ("BACKGROUND", (7, 1), (7, -1), topp_bg),
    ]))
    st.append(t)
    st.append(Spacer(1, 2 * mm))
    st.append(Paragraph("φ und ε<sub>s</sub> sind typische Literatur- bzw. Datenblattwerte (organische Festsubstanz ≈ 2,5–3, Quarz ≈ 4,7, "
                        "Silikatglas/Mineralwolle ≈ 5). Bei Perlite und Blähton zählt nur der wasserzugängliche Porenraum.", small))

    # Haupttabelle
    st.append(PageBreak())
    st.append(Paragraph("4. VWC in % abhängig von der Permittivität ε (20 °C)", h2))
    hdr = ["ε", "Topp\n(Werk)"] + [s[1] for s in SUBSTRATES]
    rows = [[Paragraph(h.replace("\n", "<br/>"), hdrs) for h in hdr]]
    csv_rows = [["eps", "Topp"] + [s[1] for s in SUBSTRATES]]
    for e in EPS_ROWS:
        vals = [topp(e)] + [crim(e, 20.0, phi, es) for _, _, phi, es in SUBSTRATES]
        rows.append([dez(e, 1)] + [dez(v) for v in vals])
        csv_rows.append([fmt(e, 1)] + [fmt(v, 2) for v in vals])
    cw = [13 * mm, 18 * mm] + [21.5 * mm] * len(SUBSTRATES)
    t = Table(rows, colWidths=cw, repeatRows=1)
    style = [
        ("FONT", (0, 1), (-1, -1), "DejaVu", 8), ("GRID", (0, 0), (-1, -1), 0.4, grid),
        ("BACKGROUND", (0, 0), (-1, 0), head_bg), ("ALIGN", (0, 1), (-1, -1), "RIGHT"),
        ("VALIGN", (0, 0), (-1, -1), "MIDDLE"), ("BACKGROUND", (1, 1), (1, -1), topp_bg),
        ("FONT", (0, 1), (0, -1), "DejaVu-Bold", 8),
    ]
    for i in range(2, len(rows), 2):
        style.append(("BACKGROUND", (2, i), (-1, i), colors.HexColor("#f5f7f9")))
    t.setStyle(TableStyle(style))
    st.append(t)
    st.append(Spacer(1, 2 * mm))
    st.append(Paragraph("Werte unter ε<sub>tr</sub> ergeben 0 %, Werte über der Porosität werden auf φ begrenzt. "
                        "Die Topp-Spalte entspricht dem VWC-Werkswert des SMT100.", small))

    # Temperatur
    st.append(PageBreak())
    st.append(Paragraph("5. Temperatureinfluss und Messbeispiel", h2))
    temps = [5, 10, 15, 20, 25, 30, 35]
    rows = [[Paragraph(x, cellb) for x in ["Substrat", "ε"] + ["%d °C" % x for x in temps]]]
    for name_sel in ["Kokos", "Steinwolle", "Torf"]:
        sid, name, phi, es = next(s for s in SUBSTRATES if s[1] == name_sel)
        for e in (10, 20, 35):
            rows.append([name, dez(e, 0)] + [dez(crim(e, tt, phi, es)) for tt in temps])
    rows.append(["ε<sub>w</sub>(T)", ""] + [dez(eps_water(tt), 2) for tt in temps])
    rows[-1][0] = Paragraph(rows[-1][0], cell)
    t = Table(rows, colWidths=[32 * mm, 14 * mm] + [22 * mm] * len(temps), repeatRows=1)
    t.setStyle(TableStyle([
        ("FONT", (0, 1), (-1, -1), "DejaVu", 8), ("GRID", (0, 0), (-1, -1), 0.4, grid),
        ("BACKGROUND", (0, 0), (-1, 0), head_bg), ("ALIGN", (1, 1), (-1, -1), "RIGHT"),
        ("VALIGN", (0, 0), (-1, -1), "MIDDLE"), ("BACKGROUND", (0, -1), (-1, -1), head_bg),
    ]))
    st.append(t)
    st.append(Spacer(1, 3 * mm))

    e0, t0 = 6.24, 6.21
    names = ["Topp (Werk)"] + [x[1] for x in SUBSTRATES]
    vals = [dez(topp(e0), 2)] + [dez(crim(e0, t0, phi, es), 2) for _, _, phi, es in SUBSTRATES]
    t = Table([[Paragraph(n, hdrs) for n in names], [v + " %" for v in vals]], colWidths=[22 * mm] * len(names))
    t.setStyle(TableStyle([
        ("FONT", (0, 1), (-1, -1), "DejaVu", 8), ("GRID", (0, 0), (-1, -1), 0.4, grid),
        ("BACKGROUND", (0, 0), (-1, 0), head_bg), ("ALIGN", (0, 1), (-1, -1), "RIGHT"),
        ("VALIGN", (0, 0), (-1, -1), "MIDDLE"), ("BACKGROUND", (0, 1), (0, 1), topp_bg),
    ]))
    st.append(KeepTogether([
        Paragraph("Messbeispiel Prüfstand (14.12.2026, SMT100 Modbus-ID 1): "
                  "ε = 6,24 (Register 624), T = 6,21 °C. Auf dem Controller gemessen und mit dieser Tabelle identisch "
                  "(Abweichung &lt; 0,01 %).", body),
        Spacer(1, 2 * mm), t]))

    st.append(Paragraph("6. Fragen an TRUEBNER", h2))
    for q in [
        "Entspricht der VWC-Werkswert des SMT100 exakt der Topp-Gleichung (Koeffizienten wie oben), oder verwenden Sie eine eigene Anpassung?",
        "Bei welcher Frequenz misst der SMT100, und ist die gemeldete Permittivität in Substraten mit hoher Leitfähigkeit (EC 2–4 mS/cm, Düngelösung) durch den Leitfähigkeitsanteil merklich erhöht? Gibt es eine Korrektur?",
        "Liegen bei Ihnen Kalibrierungen für Substrate vor (Kokos, Steinwolle, Torf, Perlite, Blähton …), mit denen wir die Voreinstellungen ersetzen oder prüfen können?",
        "Halten Sie die Parameter φ und ε<sub>s</sub> in Abschnitt 3 für plausibel, insbesondere für Steinwolle (hohe Porosität, geringes Volumen in der Sonde) und Blähton/Bims (große Partikel, Kontaktflächen)?",
        "Gibt es einen empfohlenen Einbau (Mindest-Substratvolumen, Ausrichtung), unter dem die Messung in Steinwollblöcken oder Kokosmatten gültig ist?",
        "Ist die Temperaturkompensation im SMT100 bereits in der gemeldeten Permittivität enthalten (dann dürfte die Firmware ε<sub>w</sub>(T) nicht zusätzlich korrigieren)?",
    ]:
        st.append(Paragraph("• " + q, body))
    st.append(Spacer(1, 3 * mm))
    st.append(Paragraph("Quellen: Topp, Davis &amp; Annan (1980), Water Resour. Res. 16(3); Roth, Schulin, Flühler &amp; Attinger (1990), "
                        "Water Resour. Res. 26(10); Malmberg &amp; Maryott (1956), J. Res. NBS 56(1). "
                        "Firmware-Quelltext: substrate_model.h, Tests tests/test_substrate_model.cpp.", small))

    doc.build(st, onFirstPage=footer, onLaterPages=footer)

    if out_csv:
        with open(out_csv, "w", newline="") as f:
            csv.writer(f).writerows(csv_rows)


if __name__ == "__main__":
    args = [a for a in sys.argv[1:]]
    csv_out = None
    if "--csv" in args:
        i = args.index("--csv")
        if i + 1 >= len(args) or args[i + 1].startswith("--"):
            sys.stderr.write("usage: mk_substrate_pdf.py [output.pdf] [--csv output.csv]\n"
                             "--csv needs a file name\n")
            sys.exit(2)
        csv_out = args[i + 1]
        del args[i:i + 2]
    build(args[0] if args else "docs/as_api_docs/SMT100_Substrat_VWC.pdf", csv_out)
