from tools.mc1_convert import hudstrip as hs


def test_strip_pixels_are_exact_stock_shades_and_sizes():
    dots = {(x, y): 234 - (x % 3) for x in range(8, 14) for y in range(4, 30)}
    owner = {(x, y): 6 + (x > 10) for (x, y) in dots}
    pix = hs.cell(dots, owner, False)
    allowed = {(r + k, g, b) for r, g, b in hs.SHADES for k in range(8)} | {(0, 0, 0)}
    for w, h in hs.SIZES:
        im = hs.strip(pix, False, w, h)
        assert im.size == (w, 2 * h) and {p[:3] for p in im.getdata()} <= allowed
