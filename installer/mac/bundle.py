"""Finish a private macdeployqt stage, then exercise the signed app without its SDK."""
from collections import deque
import json
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[2]
SYSTEM = ("/usr/lib/", "/System/Library/")


def run(*args, **kwargs):
    return subprocess.check_output(args, text=True, **kwargs).strip()


def require(test, error):
    if not test:
        raise RuntimeError(error)


def mach_files(contents):
    # Frameworks also contain plist files, translations and other resources.
    magic = {bytes.fromhex(s) for s in ("cffaedfe", "cafebabe", "cafebabf", "feedfacf")}
    for path in sorted(contents.rglob("*")):
        if path.is_symlink():
            target = path.resolve(strict=True)
            require(contents in target.parents, f"Link outside app: {path}")
        elif path.is_file():
            with path.open("rb") as handle:
                if handle.read(4) in magic:
                    yield path


def load_commands(binary):
    # Read actual load commands so LC_ID_DYLIB is never mistaken for an import.
    commands = run("otool", "-l", binary)
    return re.findall(r"^\s*cmd (LC_\w+)\n\s*cmdsize \d+\n\s*(?:name|path) (.+?) \(offset \d+\)",
                      commands, re.MULTILINE)


def deploy_plugins(contents, qt):
    plugins = contents / "PlugIns"
    for group in ("permissions", "canbus", "tls"):
        for src in (qt / "plugins" / group).glob("*.dylib"):
            if group == "permissions" and "bluetooth" not in src.name.lower():
                continue
            target = plugins / group / src.name
            if not target.exists() and not src.name.endswith("_debug.dylib"):
                target.parent.mkdir(exist_ok=True, parents=True)
                shutil.copyfile(src.resolve(), target)
    require((plugins / "platforms/libqcocoa.dylib").is_file(), "Missing Cocoa platform plugin")
    # The official Darwin SDK normally embeds this plugin statically via Qt's
    # target finalizer and the usage descriptions in Info.plist.
    dynamic = any("bluetooth" in p.name.lower() for p in (plugins / "permissions").glob("*.dylib"))
    embedded = b"darwinbluetoothpermission" in (contents / "MacOS/WaveTrace").read_bytes().lower()
    require(dynamic or embedded, "Missing Qt Bluetooth permission plugin")
    print("Qt Bluetooth permissions:", "dynamic" if dynamic else "linked")


def relocate(contents, broker, arch, deps=None):
    macos = contents / "MacOS"
    frameworks = contents / "Frameworks"
    cellar = Path(run("brew", "--cellar")).resolve()
    brew_lib = Path(run("brew", "--prefix")) / "lib"
    require((macos / "mosquitto").is_file() and not (macos / "mosquitto").is_symlink(),
            "Mosquitto must be bundled as an executable")
    if deps:
        require(broker.parent.parent == deps and (deps / "lib").resolve(strict=True) == deps / "lib",
                "Invalid source dependency prefix")
        # Intel builds may use locally compiled HIDAPI, cJSON and Mosquitto
        # alongside a keg-only OpenSSL installation.
        extra = (deps / "lib", Path(run("brew", "--prefix", "openssl@3")) / "lib")
        kegs = set()
    else:
        extra = ()
        kegs = {broker.parent.parent, Path(run("brew", "--prefix", "hidapi")).resolve()}
    sources = {macos / "mosquitto": broker}
    queue = deque(mach_files(contents))
    done = []

    def locate(name, binary, rpaths):
        original = sources.get(binary, binary)

        def expand(value):
            return Path(value.replace("@loader_path", str(original.parent))
                        .replace("@executable_path", str(original.parent if original == broker else macos)))

        # Use the Qt framework layout deployed by macdeployqt, including Versions/A.
        framework = re.search(r"([^/]+\.framework/.*)$", name)
        if framework:
            target = frameworks / framework.group(1)
            require(target.is_file(), f"Undeployed framework: {name} ({binary})")
            return target.resolve()
        target = frameworks / Path(name).name
        if name.startswith("@rpath/"):
            subpath = name[len("@rpath/"):]
            choices = [expand(p) / subpath for p in rpaths]
            choices.extend([original.parent / subpath, original.parent.parent / "lib" / subpath])
            choices.extend(directory / subpath for directory in (*extra, brew_lib))
        else:
            choices = [expand(name)]
        # Resolve symlinks before checking the Cellar or the private lib directory.
        # In particular the source and build trees under WT_DEPS are not library roots.
        for candidate in choices:
            source = candidate.resolve()
            if not source.is_file():
                continue
            if contents in source.parents:
                return source
            if cellar in source.parents:
                formula, version, *_ = source.relative_to(cellar).parts
                kegs.add(cellar / formula / version)
            elif not deps or (deps / "lib") not in source.parents:
                continue
            require(target not in sources or sources[target] == source, f"Library collision: {target}")
            if not target.exists():
                shutil.copyfile(source, target)
                queue.append(target)
            sources[target] = source
            return target
        require(target.is_file(), f"Unresolved dependency: {name} ({binary})")
        return target.resolve()

    while queue:
        binary = queue.popleft()
        done.append(binary)
        binary.chmod(0o755)
        architectures = run("lipo", "-archs", binary).split()
        require(arch in architectures, f"Wrong architecture: {binary}: {architectures}")
        if len(architectures) > 1:
            single = binary.with_name(binary.name + ".thin")
            run("lipo", binary, "-thin", arch, "-output", single)
            single.chmod(0o755)
            single.replace(binary)
        commands = load_commands(binary)
        require(commands, f"Unreadable Mach-O image: {binary}")
        rpaths = [path for cmd, path in commands if cmd == "LC_RPATH"]
        edits = []
        for cmd, name in commands:
            if cmd == "LC_ID_DYLIB":
                if name.startswith("/"):
                    edits.extend(["-id", "@rpath/" + str(binary.relative_to(frameworks))
                                  if frameworks in binary.parents else "@rpath/" + binary.name])
            elif cmd == "LC_RPATH":
                if not name.startswith(("@executable_path/", "@loader_path/")):
                    edits.extend(["-delete_rpath", name])
            elif name.startswith(SYSTEM):
                continue
            else:
                target = locate(name, binary, rpaths)
                new_name = "@loader_path/" + os.path.relpath(target, binary.parent)
                if new_name != name:
                    edits.extend(["-change", name, new_name])
        if edits:
            run("install_name_tool", *edits, binary)

    for binary in done:
        for cmd, name in load_commands(binary):
            if cmd in ("LC_ID_DYLIB", "LC_RPATH") or name.startswith(SYSTEM):
                continue
            resolved = (binary.parent / name[len("@loader_path/"):]).resolve()
            require(name.startswith("@loader_path/") and resolved in done,
                    f"Unbundled dependency: {binary} -> {name}")
    print(f"Verified {len(done)} Mach-O images ({arch})")
    return done, kegs


def licenses(resources, qt, kegs, deps=None):
    dest = resources / "licenses"
    shutil.copytree(ROOT / "installer/licenses/mosquitto", dest / "mosquitto")
    qt_dest = dest / "Qt"
    qt_dest.mkdir()
    for base in (qt, qt.parent, qt.parent.parent):
        folder = base / "Licenses"
        if folder.is_dir():
            shutil.copytree(folder, qt_dest, dirs_exist_ok=True)
            break
    if os.getenv("RUNNER_TEMP"):
        source = Path(os.environ["RUNNER_TEMP"]) / "qtmqtt/LICENSES"
        if source.is_dir():
            shutil.copytree(source, qt_dest / "QtMqtt")
    # The minimal binary Qt SDK may omit the top-level Licenses directory.
    for name in ("GPL-3.0-only.txt", "LGPL-3.0-only.txt"):
        if not any(qt_dest.rglob(name)):
            version = run(qt / "bin/qmake", "-query", "QT_VERSION")
            url = f"https://raw.githubusercontent.com/qt/qtbase/v{version}/LICENSES/{name}"
            run("curl", "-fsSL", "--retry", "3", "--proto", "=https", "-o", qt_dest / name, url)
    components = []
    packages = [(keg.parent.name, keg.name, keg) for keg in sorted(kegs)]
    if deps:
        packages.extend((name, "(source build)", deps / "src" / name)
                        for name in ("hidapi", "mosquitto", "cjson"))
    for package, version, source_dir in packages:
        components.append(f"{package} {version}")
        folder = dest / package
        folder.mkdir(exist_ok=True)
        for source in source_dir.iterdir():
            if source.is_file() and source.name.lower().startswith(("licen", "copying", "copyright", "notice", "edl-")):
                shutil.copyfile(source, folder / source.name)
        if (source_dir / "LICENSES").is_dir():
            shutil.copytree(source_dir / "LICENSES", folder / "LICENSES", dirs_exist_ok=True)
        if not any(folder.iterdir()):
            print(f"::warning::Missing license file for {package}")
    (resources / "THIRD-PARTY-NOTICES.txt").write_text(
        "Qt SDK and Qt MQTT: https://www.qt.io/ and https://code.qt.io/\n"
        "Eclipse Mosquitto is redistributed under the Eclipse Distribution License 1.0.\n"
        "The STEP viewer uses occt-import-js and Open CASCADE Technology. See licenses/step/NOTICE.txt.\n"
        "Third-party license texts are in licenses/.\n\nBundled components:\n"
        + "\n".join(components) + "\n", encoding="utf-8")


def sign(app, binaries):
    def sign_one(path):
        run("codesign", "--force", "--sign", "-", "--timestamp=none", path)

    for binary in binaries:
        if binary != app / "Contents/MacOS/WaveTrace" and ".framework/" not in str(binary):
            sign_one(binary)
    for framework in sorted(app.rglob("*.framework"), key=lambda p: -len(p.parts)):
        sign_one(framework)
    sign_one(app)
    run("codesign", "--verify", "--deep", "--strict", "--verbose=2", app)


def smoke(macos, version):
    # No Qt SDK, plugin paths, Homebrew binaries or DYLD overrides in the child.
    env = {k: os.environ[k] for k in ("HOME", "TMPDIR", "USER", "LOGNAME", "LANG") if k in os.environ}
    env["PATH"] = "/usr/bin:/bin:/usr/sbin:/sbin"

    def cli(*args):
        result = subprocess.run([macos / "WaveTrace-cli", *args], env=env, cwd=macos,
                                text=True, capture_output=True, timeout=35)
        require(result.returncode == 0, f"CLI {args}: {result.stderr} {result.stdout}")
        if args == ("--version",):
            return result.stdout.strip()
        response = json.loads(result.stdout)
        require(response.get("ok"), f"CLI {args}: {response.get('error')}")
        return response

    require(cli("--version") == "WaveTrace-cli " + version, "CLI version and bundle mismatch")
    help_text = run(macos / "mosquitto", "-h", env=env, stderr=subprocess.STDOUT, timeout=10)
    require("mosquitto version" in help_text.lower(), "Broker not runnable")
    window = cli("new")
    ident = window["window"]
    require(window.get("isolated") and ident, "Expected a new isolated window")
    try:
        listed = next((item for item in cli("list")["windows"] if item["window"] == ident), {})
        require(listed.get("initialized") and listed.get("access") == "control", "WebKit not ready")
        settings = cli("--window", ident, "settings", "mqtt")
        require(settings.get("window") == ident and "ui" in settings["tools"]["mqtt"],
                "The WebKit settings bridge did not reply")
        # Verify that the signed app can launch its private broker worker.
        with socket.socket() as listener:
            listener.bind(("127.0.0.1", 0))
            port = listener.getsockname()[1]
        cli("--window", ident, "broker", "start", str(port))
        for _ in range(35):
            broker = cli("--window", ident, "status")["broker"]
            if broker["status"] in ("running", "error"):
                break
            time.sleep(0.15)
        require(broker["status"] == "running" and broker["host"] == "127.0.0.1",
                "Bundled MQTT server failed to start: " + broker.get("error", ""))
        cli("--window", ident, "broker", "stop")
        print("Signed app: local MQTT service started and stopped")
    finally:
        cli("--window", ident, "close")
    for _ in range(30):
        if all(item["window"] != ident for item in cli("list")["windows"]):
            print("Signed app: CLI new → list → settings mqtt → close OK")
            return
        time.sleep(0.1)
    raise RuntimeError("Isolated app did not close")


def main(app, qt, broker, arch, version):
    app, qt, broker = (Path(path).resolve(strict=True) for path in (app, qt, broker))
    contents = app / "Contents"
    deps = Path(os.environ["WT_DEPS"]).resolve(strict=True) if os.getenv("WT_DEPS") else None
    deploy_plugins(contents, qt)
    binaries, kegs = relocate(contents, broker, arch, deps)
    licenses(contents / "Resources", qt, kegs, deps)
    sign(app, binaries)
    smoke(contents / "MacOS", version)


if __name__ == "__main__":
    main(*sys.argv[1:])
