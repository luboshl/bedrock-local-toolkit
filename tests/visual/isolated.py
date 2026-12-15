"""Run the full build or the launcher notice test on an inactive Windows desktop."""

import argparse
import ctypes as ct
from ctypes import wintypes as wt
from pathlib import Path
import subprocess
import sys
import uuid

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
kernel = ct.WinDLL("kernel32", use_last_error=True)
user = ct.WinDLL("user32", use_last_error=True)


class StartupInfo(ct.Structure):
    _fields_ = [
        ("cb", wt.DWORD), ("reserved", wt.LPWSTR), ("desktop", wt.LPWSTR),
        ("title", wt.LPWSTR), ("position_size_and_fill", wt.DWORD * 7),
        ("flags", wt.DWORD), ("show", wt.WORD), ("reserved_size", wt.WORD),
        ("reserved_data", wt.LPVOID), ("standard_handles", wt.HANDLE * 3),
    ]


class ProcessInfo(ct.Structure):
    _fields_ = [
        ("process", wt.HANDLE), ("thread", wt.HANDLE), ("pid", wt.DWORD), ("tid", wt.DWORD),
    ]


def api(library, name, result, *args):
    function = getattr(library, name)
    function.restype = result
    function.argtypes = args
    return function


def checked(result):
    if not result:
        raise ct.WinError(ct.get_last_error())
    return result


def launch(name, mode, source):
    create_desktop = api(user, "CreateDesktopW", wt.HANDLE, wt.LPCWSTR, wt.LPCWSTR, wt.LPVOID,
                         wt.DWORD, wt.DWORD, wt.LPVOID)
    close_desktop = api(user, "CloseDesktop", wt.BOOL, wt.HANDLE)
    create_process = api(kernel, "CreateProcessW", wt.BOOL, wt.LPCWSTR, wt.LPWSTR,
                         wt.LPVOID, wt.LPVOID, wt.BOOL, wt.DWORD, wt.LPVOID, wt.LPCWSTR,
                         ct.POINTER(StartupInfo), ct.POINTER(ProcessInfo))
    wait = api(kernel, "WaitForSingleObject", wt.DWORD, wt.HANDLE, wt.DWORD)
    close_handle = api(kernel, "CloseHandle", wt.BOOL, wt.HANDLE)
    exit_code = api(kernel, "GetExitCodeProcess", wt.BOOL, wt.HANDLE, ct.POINTER(wt.DWORD))
    args = [sys.executable, "-I", str(Path(__file__).resolve()), mode,
            "--source-root", str(source), "--child", name]
    command = ct.create_unicode_buffer(subprocess.list2cmdline(args))
    startup = StartupInfo(cb=ct.sizeof(StartupInfo), desktop=name)
    info = ProcessInfo()
    # No SwitchDesktop call. No inherited console, handles or input automation.
    desktop = checked(create_desktop(name, None, None, 0, 0x01FF, None))
    try:
        checked(create_process(sys.executable, command, None, None, False, subprocess.CREATE_NO_WINDOW,
                               None, str(ROOT), ct.byref(startup), ct.byref(info)))
        checked(wait(info.process, 0xFFFFFFFF) == 0)
        code = wt.DWORD()
        checked(exit_code(info.process, ct.byref(code)))
        return code.value
    finally:
        if info.thread:
            close_handle(info.thread)
        if info.process:
            close_handle(info.process)
        close_desktop(desktop)


def run_child(name, mode, source, output):
    thread_id = api(kernel, "GetCurrentThreadId", wt.DWORD)
    thread_desktop = api(user, "GetThreadDesktop", wt.HANDLE, wt.DWORD)
    object_info = api(user, "GetUserObjectInformationW", wt.BOOL, wt.HANDLE, ct.c_int,
                      wt.LPVOID, wt.DWORD, ct.POINTER(wt.DWORD))
    actual = ct.create_unicode_buffer(256)
    needed = wt.DWORD()
    checked(object_info(thread_desktop(thread_id()), 2, actual, ct.sizeof(actual), ct.byref(needed)))
    if actual.value != name:
        raise RuntimeError("Inactive desktop verification failed")
    if mode == "build":
        commands = [["pwsh", "-NoProfile", "-NonInteractive", "-File", str(source / "build.ps1"), "-Test"]]
    else:
        project = str(HERE / "NoticeTest.csproj")
        commands = [
            ["dotnet", "restore", project, "--configfile", str(ROOT / "NuGet.Config")],
            ["dotnet", "run", "--project", project, "--no-restore", "--",
             str(source / "artifacts/launcher/Launcher.dll"), str(output / "error.png"), name],
        ]
    with (output / "run.log").open("xb") as log:
        log.write(f"Verified inactive desktop {name}\n".encode())
        log.flush()
        for command in commands:
            result = subprocess.run(command, cwd=source, stdin=subprocess.DEVNULL,
                                    stdout=log, stderr=subprocess.STDOUT)
            if result.returncode:
                return result.returncode
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=["build", "error"])
    parser.add_argument("--source-root", type=Path, default=ROOT)
    parser.add_argument("--child", type=uuid.UUID, help=argparse.SUPPRESS)
    args = parser.parse_args()
    name = str(args.child or uuid.uuid4())
    source = args.source_root.resolve(strict=True)
    output = ROOT / "artifacts/visual" / name
    if args.child:
        return run_child(name, args.mode, source, output)
    output.mkdir(parents=True)
    print(f"Isolated {args.mode} output: {output}", flush=True)
    code = launch(name, args.mode, source)
    log = output / "run.log"
    if not log.exists():
        raise RuntimeError(f"Child failed before producing a verified desktop log (exit {code})")
    print(log.read_text(encoding="utf-8", errors="replace"))
    return code


if __name__ == "__main__":
    sys.exit(main())
