"""Where the launcher's files are. What the old launchers made on this PC (3.8 GB of pictures, the first copy of the title
list) is only read, where it is; everything written goes into launcher/data/ (git-ignored)."""
import os

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
DATA = os.path.join(HERE, "data")
AMIGA_REPO = os.path.join(os.path.dirname(REPO), "amiga-tango")
AMIGA_WEB = os.path.join(AMIGA_REPO, "web")
AMIGA_DATA = os.path.join(DATA, "amiga")

ACORN_REPO = os.path.join(os.path.dirname(REPO), "acorn-tango")
ACORN_WEB = os.path.join(ACORN_REPO, "web")
ACORN_DATA = os.path.join(DATA, "acorn")
C64_DATA = os.path.join(DATA, "c64")
_COLLECTION = os.path.join(ACORN_REPO, "downloads", "sdcard", "multi_disk_image.img")     # what is on Multicore-1's card

OUR_COLLECTION = os.path.join(ACORN_DATA, "multi_disk_image.img")       # once a disk was added: acorn-tango's stays as it is


def collection():
    return OUR_COLLECTION if os.path.exists(OUR_COLLECTION) else _COLLECTION


def amiga(rel):
    """A file of the Amiga side to read: ours if there is one, else amiga-tango's."""
    parts = rel.split("/")
    mine = os.path.join(AMIGA_DATA, *parts)
    return mine if os.path.exists(mine) else os.path.join(AMIGA_WEB, *parts)
