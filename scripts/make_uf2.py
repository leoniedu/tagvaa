# PlatformIO post-build step: firmware.hex -> firmware/<env>.uf2 (nRF52840 family 0xADA52840).
# Uses uf2conv.py shipped with the Adafruit nRF52 core.
import os

Import("env")

UF2_FAMILY = "0xADA52840"


def hex_end(hex_path):
    """One past the highest address an Intel hex file writes."""
    base, end = 0, 0
    with open(hex_path) as f:
        for line in f:
            line = line.strip()
            if not line.startswith(":"):
                continue
            n, addr, kind = int(line[1:3], 16), int(line[3:7], 16), int(line[7:9], 16)
            data = line[9:9 + 2 * n]
            if kind == 0:
                end = max(end, base + addr + n)
            elif kind == 2:
                base = int(data, 16) << 4
            elif kind == 4:
                base = int(data, 16) << 16
    return end


def check_app_end(hex_path, limit):
    end = hex_end(hex_path)
    print(f"app image ends at 0x{end:05X} (limit 0x{limit:05X})")
    return end <= limit


def make_uf2(source, target, env):
    hex_path = str(target[0])
    limit = env.GetProjectOption("custom_app_end_max", "")
    if limit and not check_app_end(hex_path, int(limit, 0)):
        print("ERROR: the firmware image overlaps the flash reserved for keys and outings")
        env.Exit(1)
    out_dir = os.path.join(env.subst("$PROJECT_DIR"), "firmware")
    os.makedirs(out_dir, exist_ok=True)
    uf2_path = os.path.join(out_dir, env.subst("$PIOENV") + ".uf2")
    framework = env.PioPlatform().get_package_dir("framework-arduinoadafruitnrf52")
    uf2conv = os.path.join(framework, "tools", "uf2conv", "uf2conv.py")
    env.Execute(f'"$PYTHONEXE" -W ignore::SyntaxWarning "{uf2conv}" -f {UF2_FAMILY} -c -o "{uf2_path}" "{hex_path}"')


env.AddPostAction("$BUILD_DIR/${PROGNAME}.hex", make_uf2)
