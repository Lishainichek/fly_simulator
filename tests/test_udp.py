import os
import signal
import socket
import subprocess
import tempfile
import time
import unittest
from pathlib import Path

os.chdir(Path(__file__).resolve().parents[1])
HOST = "127.0.0.1"
ROLES = ["orders", "dispatcher", "drones", "stations"]


class UdpTests(unittest.TestCase):
    def setUp(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.bind((HOST, 0))
            self.port = str(sock.getsockname()[1])

    def start(self, *args):
        log = tempfile.TemporaryFile()
        self.addCleanup(log.close)
        proc = subprocess.Popen(args, stdout=log, stderr=subprocess.STDOUT)
        self.addCleanup(self.stop, proc)
        proc.log = log
        return proc

    def stop(self, proc):
        if proc.poll() is None:
            proc.kill()
            proc.wait()

    def output(self, proc):
        return os.pread(proc.log.fileno(), 1000000, 0).decode()

    def wait_for(self, proc, text, timeout=5):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            log = self.output(proc)
            if text in log:
                return log
            if proc.poll() is not None:
                break
            time.sleep(0.01)
        self.fail(f"Missing {text!r} in {self.output(proc)[-800:]}")

    def finish(self, proc, code=0):
        proc.wait(timeout=10)
        log = self.output(proc)
        self.assertEqual(proc.returncode, code, log[-800:])
        return log

    def server(self, scenario="small", delay=25, startup=450, extra=()):
        proc = self.start("./fly_udp_server", "--bind", "0.0.0.0", "--port", self.port,
                          "--scenario", f"scenarios/{scenario}.txt", "--delay", str(delay),
                          "--startup-ms", str(startup), *extra)
        self.wait_for(proc, "UDP server listening")
        return proc

    def client(self, role="observer", *args):
        address = ["--host", HOST, "--port", self.port]
        if role == "observer":
            return self.start("./fly_udp_observer", *address, *args)
        return self.start("./fly_udp_client", *address, "--role", role, *args)

    def peer(self):
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.addCleanup(sock.close)
        sock.settimeout(2)
        sock.connect((HOST, int(self.port)))
        return sock

    def receive(self, sock, prefix):
        end = time.monotonic() + 3
        while time.monotonic() < end:
            msg = sock.recv(2048).decode()
            if msg.startswith(prefix):
                return msg
        self.fail(f"Missing UDP message {prefix}")

    def test_role_filters_and_map(self):
        server = self.server(extra=["--quiet"])
        observer = self.client()
        view = self.client("observer", "--map")
        clients = {role: self.client(role) for role in ROLES}
        full = self.finish(observer)
        for role, client in clients.items():
            log = self.finish(client)
            self.assertIn(f"EVENT {role} ", full)
            self.assertIn(f"EVENT {role} ", log)
            self.assertNotIn("STATE ", log)
            for other in ROLES:
                if other != role:
                    self.assertNotIn(f"EVENT {other} ", log)
            self.assertIn("FINISHED tick=8 interrupted=0", log)
        self.assertIn("FINISHED tick=8 delivered=1 failed=0 distance=8", full)
        self.assertIn("DRONE id=1", full)
        self.assertIn("STATION id=1", full)
        frames = self.finish(view)
        self.assertIn("MAP tick=0", frames)
        self.assertIn("MAP tick=8", frames)
        self.assertIn("..o", frames)
        self.assertIn("Total flight distance: 8", self.finish(server))

    def test_reconnect(self):
        server = self.server("demo", delay=15)
        main = self.client()
        first = self.client()
        drones = self.client("drones")
        self.wait_for(first, "STATE tick=6 ")
        self.wait_for(drones, "flights suspended")
        for client in (first, drones):
            client.send_signal(signal.SIGINT)
            self.assertNotIn("FINISHED", self.finish(client))
        self.wait_for(main, "STATE tick=12 ")
        second = self.client()
        new_drones = self.client("drones")
        for client in (main, second):
            log = self.finish(client)
            self.assertIn("FINISHED tick=150 delivered=4 failed=2 distance=163", log)
            self.assertIn("route replanned", log)
            self.assertIn("ORDER id=", log)
        self.assertNotIn("WELCOME observer tick=0", self.output(second))
        self.assertIn("DRONE id=", self.finish(new_drones))
        self.assertIn("EVENT drones ", self.output(new_drones))
        self.assertIn("disconnected", self.finish(server))

    def test_live_order_and_duplicate(self):
        server = self.server(delay=80)
        observer = self.client()
        self.wait_for(observer, "STATE tick=2 ")
        args = ["--add", "2", "2", "1", "4", "25"]
        first = self.client("orders", *args)
        self.wait_for(first, "ACCEPTED id=2")
        second = self.client("orders", *args)
        self.assertIn("ACCEPTED id=2", self.finish(second))
        self.finish(first)
        log = self.finish(observer)
        self.assertEqual(log.count("Order #2 received"), 1)
        self.assertIn("FINISHED tick=15 delivered=2 failed=0 distance=14", log)
        self.assertIn("Total orders: 2", self.finish(server))

    def test_invalid_requests(self):
        server = self.server(startup=900)
        sock = self.peer()
        sock.send(b"ROLE unknown")
        self.receive(sock, "ERROR")
        sock.send(b"ROLE orders\0extra")
        sock.send(b"ROLE " + b"a" * 300)
        sock.send(b"PING")
        self.receive(sock, "REJOIN")
        sock.send(b"ROLE orders")
        self.receive(sock, "WELCOME orders")
        for request in [b"ADD 2 9 2 1 4", b"ADD 1 1 2 1 4", b"ADD 2 -1 1 1 5",
                        b"ADD 4 1 1 3", b"ADD 5 1 1 3 99999999999999999999"]:
            sock.send(request)
            self.receive(sock, "ERROR")
        sock.send(b"BYE")
        self.assertIn("Total orders: 1", self.finish(server))

    def test_deadlines_and_queue(self):
        for name, result, event in [
            ("deadline", "tick=17 delivered=1 failed=2 distance=8", "Order #2 expired"),
            ("queue", "tick=13 delivered=3 failed=0 distance=14", "waiting for slot")
        ]:
            server = self.server(name, delay=10)
            log = self.finish(self.client())
            self.assertIn("FINISHED " + result, log)
            self.assertIn(event, log)
            self.finish(server)

    def test_time_limit(self):
        server = self.server(extra=["--max-time", "3"])
        log = self.finish(self.client())
        self.assertIn("failed: simulation time limit", log)
        self.assertIn("status=RETURNING", log)
        self.assertIn("FINISHED tick=3 delivered=0 failed=1 distance=3", log)
        self.assertIn("Orders in progress: 0", self.finish(server))

    def test_server_interrupt(self):
        for sig in (signal.SIGINT, signal.SIGTERM):
            server = self.server("demo")
            clients = [self.client(role) for role in ROLES + ["observer"]]
            for client in clients:
                self.wait_for(client, "WELCOME ")
            self.wait_for(clients[-1], "STATE tick=2 ")
            server.send_signal(sig)
            for client in clients:
                self.assertIn("interrupted=1", self.finish(client))
            self.assertIn("SIMULATION STATISTICS", self.finish(server))

    def test_finish_retry(self):
        server = self.server()
        sock = self.peer()
        sock.send(b"ROLE observer")
        first = self.receive(sock, "FINISHED ")
        self.assertEqual(first, self.receive(sock, "FINISHED "))
        sock.send(b"ACK")
        self.assertIn("finished", self.finish(server))

    def test_missing_heartbeat(self):
        server = self.server("demo", delay=50)
        silent = self.client("drones")
        active = self.client("stations")
        self.wait_for(silent, "WELCOME drones")
        self.stop(silent)
        self.wait_for(server, "timeout", timeout=6)
        server.terminate()
        self.assertIn("interrupted=1", self.finish(active))
        self.finish(server)

    def test_server_crash(self):
        server = self.server("demo")
        observer = self.client()
        self.wait_for(observer, "WELCOME observer")
        self.stop(server)
        self.assertIn("Server timeout", self.finish(observer, 1))

    def test_client_retries(self):
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.addCleanup(sock.close)
        sock.settimeout(3)
        sock.bind((HOST, int(self.port)))
        client = self.client("orders", "--add", "2", "2", "1", "4", "25")
        hello, address = sock.recvfrom(1024)
        self.assertEqual(hello, b"ROLE orders")
        self.assertEqual(sock.recvfrom(1024), (hello, address))
        sock.sendto(b"WELCOME orders tick=0", address)
        order, address = sock.recvfrom(1024)
        self.assertEqual(order, b"ADD 2 2 1 4 25")
        self.assertEqual(sock.recvfrom(1024), (order, address))
        sock.sendto(b"ACCEPTED id=2", address)
        sock.sendto(b"FINISHED tick=15 interrupted=0", address)
        self.assertEqual(sock.recvfrom(1024), (b"ACK", address))
        self.assertIn("ACCEPTED id=2", self.finish(client))

    def test_client_limit(self):
        server = self.server(startup=3000)
        peers = [self.peer() for _ in range(65)]
        for sock in peers[:64]:
            sock.send(b"ROLE observer")
            self.receive(sock, "WELCOME observer")
        peers[-1].send(b"ROLE observer")
        self.receive(peers[-1], "ERROR server full")
        peers[0].send(b"BYE")
        self.wait_for(server, "disconnected")
        peers[-1].send(b"ROLE observer")
        self.receive(peers[-1], "WELCOME observer")
        for sock in peers[1:]:
            sock.send(b"BYE")
        server.terminate()
        self.finish(server)

    def test_bad_arguments(self):
        for args in [
            ("./fly_udp_server", "--bind", HOST, "--port", "65536"),
            ("./fly_udp_server", "--bind", HOST, "--port", self.port, "--delay"),
            ("./fly_udp_client", "--host", HOST, "--port", "0", "--role", "orders"),
            ("./fly_udp_client", "--host", HOST, "--port", self.port, "--role", "bad"),
            ("./fly_udp_observer", "--host", "bad", "--port", self.port)
        ]:
            self.finish(self.start(*args), 1)


if __name__ == "__main__":
    unittest.main(verbosity=2)
