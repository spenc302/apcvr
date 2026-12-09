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
arm64ec = root / "dlls/ntdll/signal_arm64ec.c"

for path in (loader, server, signal, thread, arm64ec):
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

# Match Wine's ARM64EC callback pointer types to FEX's BTInterface.h. The
# return values are currently ignored by Wine, but the function-pointer ABI
# declarations must still describe the exported functions accurately.
arm64ec_text = arm64ec.read_text()
for old, new in (
    ("static void     (WINAPI *pResetToConsistentState)",
     "static NTSTATUS (WINAPI *pResetToConsistentState)"),
    ("static void     (WINAPI *pThreadTerm)",
     "static NTSTATUS (WINAPI *pThreadTerm)"),
):
    if old in arm64ec_text:
        arm64ec_text = arm64ec_text.replace(old, new, 1)
    elif new not in arm64ec_text:
        raise SystemExit(f"Could not align Wine/FEX ARM64EC callback declaration: {new}")
if "static NTSTATUS (WINAPI *pResetToConsistentState)" not in arm64ec_text or \
   "static NTSTATUS (WINAPI *pThreadTerm)" not in arm64ec_text:
    raise SystemExit("Wine ARM64EC callback return types do not match FEX.")
arm64ec.write_text(arm64ec_text)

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
pipe_start = server_text.find("static int init_thread_pipe(void)")
pipe_end = server_text.find("process_exit_wrapper", pipe_start)
if pipe_start < 0 or pipe_end < 0:
    raise SystemExit("Could not locate Wine per-thread signal-stack and pipe setup.")
pipe_body = server_text[pipe_start:pipe_end]
require_order("init_thread_pipe", pipe_body, [
    "sigaltstack(",
    "server_pipe( reply_pipe )",
    "server_pipe( ntdll_get_thread_data()->wait_fd )",
    "wine_server_send_fd( reply_pipe[1] )",
])

process_start = server_text.find("size_t server_init_process(void)")
process_end = server_text.find("void server_init_process_done", process_start)
if process_start < 0 or process_end < 0:
    raise SystemExit("Could not locate server_init_process.")
process_body = server_text[process_start:process_end]
require_order("server_init_process", process_body, [
    "fd_socket = server_connect();",
    "pthread_sigmask( SIG_BLOCK, &server_block_set, NULL );",
    "reply_pipe = init_thread_pipe();",
    "SERVER_START_REQ( init_first_thread )",
    "wine_server_call( req )",
])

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
if "SA_SIGINFO | SA_RESTART | SA_ONSTACK" not in signal_text or "sigaction( SIGSEGV" not in signal_text:
    raise SystemExit("ARM64 process signal-handler installation changed.")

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
if "pthread_attr_setstack( &pthread_attr, thread_data->kernel_stack, kernel_stack_size )" not in thread_text:
    raise SystemExit("Wine pthread startup no longer uses the allocated kernel stack.")
if "pthread_create( &pthread_id" not in thread_text:
    raise SystemExit("Wine pthread-backed Windows thread creation is missing.")

print("Wine ARM64/Bionic lifecycle and FEX callback declaration checks passed.")
