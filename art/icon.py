# Draws the icon of Nox, 24 pixels a side: the flower of Nyctanthes, the
# night jasmine, whose name means "night flower". It opens at dusk and
# falls at dawn, and its petals turn as a pinwheel does. The colours are
# those of Lucerna (games/avernus/palette.nox in aerobird98/lucerna), so
# the two icons belong together: white petals edged in slate, an orange
# heart. Around the flower the icon is clear.
#
# Writes it in every form the builds need: art/icon.png, the icon of the
# Windows program (cli/icon.ico, which cli/icon.rc puts into nox.exe) and
# that of the Visual Studio Code extension (editors/vscode/icon.png, 8
# times as large: the extension's own icon and that of .nox files). The
# flower can be drawn over here; run this again afterwards.
#
#   python3 art/icon.py
import os
from PIL import Image

N = 24
PALETTE = {
    "W": (0xff, 0xff, 0xff, 255),  # white: the petals near the heart
    "g": (0xda, 0xda, 0xda, 255),  # grey4: the petals farther out
    "s": (0xad, 0xb8, 0xcf, 255),  # slate3: their edges
    "O": (0xff, 0xa1, 0x5d, 255),  # orange3: round the heart
    "o": (0xd7, 0x70, 0x05, 255),  # orange2: the heart
    "y": (0xff, 0xd5, 0x79, 255),  # gold4: its middle
}

FLOWER = [
    "                        ",
    "                        ",
    "              sg        ",
    "      gss   sgggg       ",
    "     gggss sgggggs      ",
    "     ggggs sggggss      ",
    "     ggggssWWWggs       ",
    "     gggWWsWWWWs s      ",
    "     sgWWWsWWWsssssss   ",
    "     ssWWWOOOOsWWggggs  ",
    "   sssssWOooooOWWWgggg  ",
    "  sggssssOoyyoOWWWgggg  ",
    "  ggggWWWOoyyoOssssggs  ",
    "  ggggWWWOooooOWsssss   ",
    "  sggggWWsOOOOWWWss     ",
    "   sssssssWWWsWWWgs     ",
    "      s sWWWWsWWggg     ",
    "       sggWWWssgggg     ",
    "      ssggggs sgggg     ",
    "      sgggggs ssggg     ",
    "       ggggs   ssg      ",
    "        gs              ",
    "                        ",
    "                        ",
]


def draw():
    assert len(FLOWER) == N and all(len(row) == N for row in FLOWER)
    picture = Image.new("RGBA", (N, N), (0, 0, 0, 0))
    for y in range(N):
        for x in range(N):
            if FLOWER[y][x] != " ":
                picture.putpixel((x, y), PALETTE[FLOWER[y][x]])
    return picture


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    picture = draw()
    picture.save(os.path.join(root, "art", "icon.png"))
    icon = [picture.resize((N * times, N * times), Image.NEAREST) for times in (1, 2, 4, 8)]
    icon[-1].save(os.path.join(root, "cli", "icon.ico"), sizes=[(image.width, image.height) for image in icon])
    icon[-1].save(os.path.join(root, "editors", "vscode", "icon.png"))


if __name__ == "__main__":
    main()
