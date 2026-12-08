#!/usr/bin/env python3
"""Apply small Android/Bionic Wine lifecycle fixes and guard ARM64 startup ordering."""
from pathlib import Path
import re
import sys

root = Path(sys.argv[1])
loader = root / "dlls/ntdll/unix/loader.c"
server = root / "dlls/ntdll/unix/server.c"
signal = root / "dlls/ntdll/unix/signal_arm64.c"
thread = root / "dlls/ntdll/unix/thread.c"

for path in (loader, server, signal, thread):
    if not path.is_file():
        raise SystemExit(f"Required pinned Wine lifecycle source is missing: {path}")

loader_text = loader.read_text()
old = "    char error[1024];"
new = "    char error[1024] = {0};"
if old in loader_text:
    loader_text = loader_text.replace(old, new, 1)
elif new not in loader_text:
    raise SystemExit("Could not locate wine_init_jni error buffer declaration.")

jni_start = loader_text.find("static jstring wine_init_jni")
jni_end = loader_text.find("jint JNI_OnLoad", jni_start)
if jni_start < 0 or jni_end < 0:
    raise SystemExit("Could not locate the Android wine_init_jni entry point.")
jni_body = loader_text[jni_start:jni_end]
if "char error[1024] = {0};" not in jni_body:
    raise SystemExit("wine_init_jni error buffer is not initialized.")
loader.write_text(loader_text)

def require_order(label, source, tokens):
    positions = [source.find(token) for token in tokens]
    if any(position < 0 for position in positions):
        raise SystemExit(f"Wine ARM64 lifecycle check failed: missing token in {label}.")
    if positions != sorted(positions):
        raise SystemExit(f"Wine ARM64 lifecycle order changed in {label}.")

main_start = loader_text.find("static void start_main_thread(void)")
main_end = loader_text.find("#ifdef __ANDROID__", main_start)
if main_start < 0 or main_end < 0:
    raise SystemExit("Could not locate start_main_thread.")
main_body = loader_text[main_start:main_end]
require_order("start_main_thread", main_body, [
    "signal_init_threading();",
    "server_init_process();",
    "init_thread_stack( teb",
    "load_ntdll();",
    "server_init_process_done();",
])

server_text = server.read_text()
done_start = server_text.find("void server_init_process_done(void)")
done_end = server_text.find("void server_init_thread", done_start)
if done_start < 0 or done_end < 0:
    raise SystemExit("Could not locate server_init_process_done.")
done_body = server_text[done_start:done_end]
require_order("server_init_process_done", done_body, [
    "signal_init_process();",
    "SERVER_START_REQ( init_process_done )",
    "signal_start_thread(",
])

signal_text = signal.read_text()
match = re.search(
    r"void signal_init_threading\s*\(\s*void\s*\)\s*\{\s*\}",
    signal_text,
)
if not match:
    raise SystemExit("Expected ARM64 signal_init_threading implementation changed.")
if "signal_start_thread" not in signal_text or "init_syscall_frame" not in signal_text:
    raise SystemExit("ARM64 signal context trampoline is missing.")

thread_text = thread.read_text()
thread_start = thread_text.find("static void start_thread( TEB *teb )")
thread_end = thread_text.find("get_machine_context_size", thread_start)
if thread_start < 0 or thread_end < 0:
    raise SystemExit("Could not locate pthread-backed Wine start_thread.")
thread_body = thread_text[thread_start:thread_end]
require_order("start_thread", thread_body, [
    "pthread_setspecific( teb_key, teb );",
    "server_init_thread(",
    "signal_start_thread(",
])

print("Wine ARM64/Bionic startup lifecycle source checks passed.")
