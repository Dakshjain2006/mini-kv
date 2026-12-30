"""Starts the real server and talks to it over TCP.

Usage: python3 tests/server_test.py build/kv_server
"""
import os
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time


class Client:
    def __init__(self, port):
        self.socket = socket.create_connection(("127.0.0.1", port), timeout=10)
        self.file = self.socket.makefile("rwb")

    def run(self, command):
        self.file.write(command.encode() + b"\n")
        self.file.flush()
        return self.file.readline().decode().rstrip("\n")


def start(binary, port, log):
    process = subprocess.Popen([binary, str(port), log], stdout=subprocess.DEVNULL)
    for _ in range(100):
        try:
            Client(port)
            return process
        except OSError:
            time.sleep(0.05)
    process.kill()
    raise RuntimeError("server did not start")


def main():
    binary = sys.argv[1]
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    log = os.path.join(tempfile.mkdtemp(), "test.log")
    process = start(binary, port, log)
    try:
        # A command split across packets, then two commands in one packet
        raw = socket.create_connection(("127.0.0.1", port), timeout=10)
        raw.sendall(b"SET greeting hel")
        time.sleep(0.1)
        raw.sendall(b"lo world\nGET greeting\n")
        reader = raw.makefile("rb")
        assert reader.readline() == b"OK\n"
        assert reader.readline() == b"VALUE hello world\n"

        # 20 clients at once must not lose any update
        def work():
            client = Client(port)
            for _ in range(500):
                client.run("INCR hits")

        threads = [threading.Thread(target=work) for _ in range(20)]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join()
        assert Client(port).run("GET hits") == "VALUE 10000"

        # Kill the server without warning, restart it, and check the data
        process.send_signal(signal.SIGKILL)
        process.wait()
        process = start(binary, port, log)
        assert Client(port).run("GET hits") == "VALUE 10000"
        assert Client(port).run("GET greeting") == "VALUE hello world"
    finally:
        process.kill()
        process.wait()
    print("server test passed")


if __name__ == "__main__":
    main()
