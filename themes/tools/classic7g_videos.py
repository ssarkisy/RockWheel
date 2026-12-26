# Part of Classic's generator (make_classic7g_theme.py): designed by Sergei Sarkisian;
# GPL v2 or later, as the rest of themes/tools. Not edited by hand: its pictures are made by it.
# The Videos pane icon in stock 2.0.5's glass style, for the Videos row as stock's: a strip of film upright, two
# frames one above the other, holes down both sides. Its size, place and proportions are stock's, measured on its
# picture (frame coordinates; the note and the film share one place in stock's pane); the shapes are drawn here, the
# ink is the note's model (classic7g_note.py). The frames are the bare pane, the upper one with a faint shine.
# No stock pixel is copied.
import numpy as np
import classic7g_glass as G

BOX = (188, 52, 288, 156)
FILM = (196.0, 60.0, 280.0, 148.0)          # its edges
CORNER = 1.6
RAIL, END, BAR = 15.4, 3.8, 5.0             # the edges that hold the holes, the film above and below the frames,
FRAME_CORNER = 1.2                          # the bar between them, and the frames' corners
HOLES, HOLE, HOLE_CORNER = 8, (8.0, 5.4), 1.5       # down each side
HOLE_END = 6.6                              # from the film's end to the middle of the first hole
# ink strengths (alpha of white), the note's model: a gloss outside an arc from the left side, below its middle, to
# the right side near its top, dimmer to the right and down; the body under it, lighter by the arc; the light inner
# rim; the glow round it
GLOSS_ARC, GLOSS_EDGE = (330.0, 244.0, 180.0), 0.35
GLOSS_FADE = (0.0026, 0.0034, 0.7)
A_BODY, BODY_SLOPE, BODY_TAIL = 0.53, (0.0008, 0.0013), (0.12, 6.0)
A_RIM, GLOW = 0.2, (0.22, 1.8)
SHINE = (0.17, 0.0029)                      # over the upper frame, in the gloss: at its left edge, less a pixel
K = 8


def rounded(X, Y, x0, y0, x1, y1, r):
    """whether (x, y) is in a rounded box"""
    qx = np.abs(X - (x0 + x1) / 2) - (x1 - x0) / 2 + r
    qy = np.abs(Y - (y0 + y1) / 2) - (y1 - y0) / 2 + r
    return np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) + np.minimum(np.maximum(qx, qy), 0) < r


def frames():
    """the two frames' boxes, the upper first"""
    x0, y0, x1, y1 = FILM
    h = (y1 - y0 - 2 * END - BAR) / 2
    return [(x0 + RAIL, y, x1 - RAIL, y + h) for y in (y0 + END, y1 - END - h)]


def film(X, Y):
    x0, y0, x1, y1 = FILM
    ink = rounded(X, Y, *FILM, CORNER)
    for f in frames():
        ink &= ~rounded(X, Y, *f, FRAME_CORNER)
    w, h = HOLE
    for cx in (x0 + RAIL / 2, x1 - RAIL / 2):
        for cy in np.linspace(y0 + HOLE_END, y1 - HOLE_END, HOLES):
            ink &= ~rounded(X, Y, cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2, HOLE_CORNER)
    return ink


def covered(inside, box):
    """the coverage over box, (h, w) in 0..1, of what inside(X, Y) holds"""
    x0, y0, x1, y1 = box
    w, h = x1 - x0, y1 - y0
    X, Y = np.meshgrid(x0 + (np.arange(w * K) + 0.5) / K, y0 + (np.arange(h * K) + 0.5) / K)
    return inside(X, Y).reshape(h, K, w, K).mean(axis=(1, 3))


def fields(box):
    """the ink's strength on the film and the shine's on the upper frame"""
    X, Y = G.grid(box)
    cx, cy, r = GLOSS_ARC
    dist = np.hypot(X - cx, Y - cy) - r                   # < 0 under the arc
    gloss = 1 / (1 + np.exp(-dist / GLOSS_EDGE))
    dx, dy = X - FILM[0], Y - FILM[1]
    body = A_BODY - BODY_SLOPE[0] * dx - BODY_SLOPE[1] * dy + BODY_TAIL[0] * np.exp(np.minimum(dist, 0) / BODY_TAIL[1])
    top = np.clip(1 - GLOSS_FADE[0] * dx - GLOSS_FADE[1] * dy, GLOSS_FADE[2], 1)
    shine = np.clip(SHINE[0] - SHINE[1] * (dx - RAIL), 0, 1) * gloss
    return body + (top - body) * gloss, shine


def paint(ground, box=BOX):
    cov = covered(film, box)
    upper = covered(lambda X, Y: rounded(X, Y, *frames()[0], FRAME_CORNER), box)
    ink, shine = fields(box)
    al = np.clip(ink + A_RIM * G.rim(cov, 1.0), 0, 1)
    glow = GLOW[0] * G.soft(cov, GLOW[1])
    return G.composite(ground, np.ones_like(cov), cov * al + (1 - cov) * np.maximum(glow, shine * upper))
