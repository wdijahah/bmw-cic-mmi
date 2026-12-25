"""Run the installer's settings steps, CarPlay's settings store and the install menu's changes together on folders of the
host: the stick decides what it did before settings.txt."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "cpl/installer/cpl_install.sh").read_text()
functions = source[source.index('CPL_SET_ONLY="'):source.index("# CarPlay's DSP pieces")]
script = r"""
inst() { cmp -s "$1" "$2" || { cp "$1" "$2" && CHANGED=1; }; }
CDIR="$CAR"
""" + functions + r"""
CHANGED=0
cpl_switches
echo "CHANGED $CHANGED"
"""

menu = r"""
#undef NDEBUG
#include <assert.h>
#include "instmenu_cic.h"
#include "cpl_settings.h"
int main(int c, char **v) {
    im_cic_env e; im_cpl_info i; const char *code, *why; int rhd = 0;
    memset(&e, 0, sizeof e); e.cpl_dir = v[2]; e.stick_cplset = v[3];
    if (!strcmp(v[1], "connect")) {           /* CarPlay reads its settings */
        char n[CPL_NAME_MAX];
        cpl_settings_dir(v[2]); cpl_settings_name(n);
        printf("fps=%d drive=%d off=%d popups=%d dark=%d %s\n", cpl_settings_get(CPL_SET_FPS), cpl_settings_get(CPL_SET_DRIVE),
               cpl_settings_get(CPL_SET_OFF_DELAY), cpl_settings_get(CPL_SET_POPUPS), cpl_settings_get(CPL_SET_DARK), n);
        return 0;
    }
    if (c > 4) {                              /* the drive side switched, and this delay set */
        assert(im_drive_toggle(&e, &rhd, &code, &why) == 0);
        assert(im_off_delay_set(&e, 7, &code, &why) == -1 && im_off_delay_set(&e, atoi(v[4]), &code, &why) == 0);
    }
    im_cpl_read_info(&e, &i);
    printf("%s off=%d\n", i.rhd ? "RHD" : "LHD", i.off_delay);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    (tmp / "m.c").write_text(menu)
    common = root / "cpl/src/common"
    subprocess.run(["cc", "-std=gnu99", "-Wall", "-Wno-unused-function", "-pthread", f"-I{root / 'com/instmenu/src'}",
                    f"-I{common}", tmp / "m.c", common / "cpl_settings.c", common / "cpl_name.c", "-o", tmp / "m"], check=True)
    n = 0

    def fresh():
        """A new car, and the stick as built."""
        global n, car, usb, stick
        n += 1
        car, usb = tmp / f"car{n}", tmp / f"usb{n}"
        car.mkdir()
        usb.mkdir()
        stick = usb / "CPLSET"
        subprocess.run(["cp", "-R", root / "cpl/stick/CPLSET", stick], check=True)

    def install():
        return subprocess.run(["sh", "-c", script], env={"PATH": "/bin:/usr/bin", "CAR": str(car), "USB": str(usb)},
                              check=True, capture_output=True, text=True).stdout

    def run(what, *more):
        return subprocess.run([tmp / "m", what, car, stick, *more], check=True, capture_output=True, text=True).stdout.strip()

    def stored():
        return (car / "settings.txt").read_text()

    # a first install with a stick of the version before: all of it counts, before and after CarPlay took it over
    fresh()
    for name, text in (("drive.txt", "1\n"), ("offdelay.txt", "15\n"), ("popups.on", ""), ("name.txt", "My BMW\r\n")):
        (stick / name).write_text(text)
    assert "CHANGED 1" in install()
    assert run("menu") == "RHD off=15"
    assert run("connect") == "fps=25 drive=1 off=15 popups=1 dark=0 My BMW"
    assert run("menu") == "RHD off=15"
    assert sorted(p.name for p in car.iterdir()) == ["autostart.off", "buttons.txt", "logs.on", "settings.txt"]

    # the same stick again: only the name's CR LF makes it copied, then nothing changes
    before = stored()
    install()
    assert run("connect") and stored() == before
    (stick / "name.txt").write_text("My BMW\n")
    out = install()
    assert "CHANGED 0" in out and "SAME drive.txt" in out and "SAME popups.on" in out and "SAME maxfps.txt" in out

    # what the user changed in the car: the stick's files win, one it does not have keeps the car's
    (car / "settings.txt").write_text("fps=30\ndrive=0\noffdelay_s=20\npopups=1\ndark=night\nname=X\nfuture=1\n")
    (stick / "offdelay.txt").unlink()
    (stick / "popups.on").unlink()
    install()
    assert run("connect") == "fps=25 drive=1 off=20 popups=1 dark=2 My BMW" and "future=1\n" in stored()

    # a line of a newer version that looks alike does not count
    (car / "settings.txt").write_text("drive_x=1\ndrive=0\n")
    install()
    assert "drive=1" in run("connect")

    # maxfps.txt is in switches.list: not on the stick, it goes from the car, stored or not taken over yet
    (stick / "maxfps.txt").unlink()
    assert "SWITCH_DEFAULT maxfps.txt" in install()
    assert run("connect").startswith("fps=10 ") and "fps" not in stored()
    assert "maxfps" not in install()
    (car / "maxfps.txt").write_text("50\n")
    install()
    assert run("connect").startswith("fps=10 ")
    (car / "settings.txt").write_text("fps = 30\n")
    (car / "maxfps.txt").write_text("50\n")
    install()
    assert run("connect").startswith("fps=10 ")
    # any other one the user put into the list too
    (stick / "switches.list").write_text("maxfps.txt\npopups.on\n")
    (car / "settings.txt").write_text("popups=1\n")
    install()
    assert "popups=0" in run("connect")

    # an update from the version before: its files on the car stay until CarPlay takes them over
    fresh()
    (stick / "drive.txt").unlink()
    for name, text in (("drive.txt", "1\n"), ("popups.on", ""), ("dark.txt", "lights\n"), ("offdelay.txt", "0\n")):
        (car / name).write_text(text)
    install()
    assert run("connect") == "fps=25 drive=1 off=0 popups=1 dark=1 BMW"

    # the install menu: with CarPlay on the CIC (both places, the stick's copy the same), then taken over
    assert run("menu") == "RHD off=0" and run("menu", "10") == "LHD off=10"
    assert (stick / "drive.txt").read_text() == "0\n" and (stick / "offdelay.txt").read_text() == "10\n"
    assert "CHANGED 0" in install()
    assert run("connect") == "fps=25 drive=0 off=10 popups=1 dark=1 BMW" and run("menu") == "LHD off=10"
    # another stick than the one the menu wrote: a choice still waiting on the car does not hide the stick's
    run("menu", "30")
    (stick / "drive.txt").write_text("0\n")
    install()
    assert run("connect") == "fps=25 drive=0 off=30 popups=1 dark=1 BMW"
    # before CarPlay is on the CIC: the stick alone, and the first install takes it
    fresh()
    car.rmdir()
    assert run("menu", "20") == "RHD off=20"
    car.mkdir()
    install()
    assert run("connect") == "fps=25 drive=1 off=20 popups=0 dark=0 BMW"
print("ok")
