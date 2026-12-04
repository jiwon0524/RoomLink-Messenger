#!/usr/bin/env python3
import base64
import hashlib
import os
import shlex
import socket
import subprocess
import time
import threading
import unittest

class Client:
    def __init__(self, port):
        self.s = socket.create_connection(('127.0.0.1', port), timeout=2)
        self.s.settimeout(.3)
        self.buffer = b''
    def send(self, line):
        self.s.sendall(line.encode() + b'\n')
    def until(self, prefix):
        deadline = time.monotonic() + 2
        while time.monotonic() < deadline:
            while b'\n' in self.buffer:
                line, self.buffer = self.buffer.split(b'\n', 1)
                if line.decode().startswith(prefix): return line.decode()
            try:
                data = self.s.recv(4096)
                if not data: break
                self.buffer += data
            except socket.timeout: pass
        raise AssertionError('missing ' + prefix)
    def close(self): self.s.close()

class ServerTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with socket.socket() as s:
            s.bind(('127.0.0.1', 0)); cls.port = s.getsockname()[1]
        cls.proc = subprocess.Popen(shlex.split(os.environ.get('ROOMLINK_TEST_SERVER', './roomlink-server')) + ['127.0.0.1', str(cls.port)], stderr=subprocess.DEVNULL)
        for _ in range(100):
            try:
                with socket.create_connection(('127.0.0.1', cls.port), timeout=.1): break
            except OSError: time.sleep(.01)
        else: raise RuntimeError('server did not start')
    @classmethod
    def tearDownClass(cls):
        cls.proc.terminate(); cls.proc.wait(timeout=3)
        if cls.proc.returncode != 0: raise AssertionError("server did not shut down cleanly")
    def test_chat_and_registration(self):
        a, b, c, duplicate = [Client(self.port) for _ in range(4)]
        try:
            a.send('JOIN alice one'); a.until('OK registered')
            b.send('JOIN bob one'); b.until('OK registered')
            c.send('JOIN carol two'); c.until('OK registered')
            duplicate.send('JOIN alice other'); duplicate.until('ERR duplicate')
            a.send('MSG 안녕하세요'); self.assertEqual(b.until('MSG '), 'MSG one alice 안녕하세요')
            c.send('DM alice 비밀'); self.assertEqual(a.until('DM '), 'DM carol 비밀')
            b.send('ROOM two'); b.until('OK room')
            c.send('MSG 새 방'); self.assertEqual(b.until('MSG two'), 'MSG two carol 새 방')
            b.send('BAD'); b.until('ERR command')
        finally:
            for x in (a,b,c,duplicate): x.close()
    def test_room_isolation_and_concurrency(self):
        clients = [Client(self.port) for _ in range(4)]
        try:
            for i, c in enumerate(clients):
                c.send(f'JOIN concurrent{i} ' + ('other' if i == 3 else 'shared'))
                c.until('OK registered')
            threads = [threading.Thread(target=lambda c, n: [c.send(f'MSG {n}-{j}') for j in range(15)], args=(clients[i], i)) for i in range(3)]
            for t in threads: t.start()
            for t in threads: t.join()
            messages = {clients[0].until('MSG shared') for _ in range(45)}
            self.assertEqual(len(messages), 45)
            clients[3].send('MSG isolated')
            self.assertEqual(clients[3].until('MSG other'), 'MSG other concurrent3 isolated')
            clients[0].s.settimeout(.15)
            with self.assertRaises(AssertionError):
                clients[0].until('MSG other')
        finally:
            for c in clients: c.close()
    def test_profile_status_and_replay(self):
        a, b = Client(self.port), Client(self.port)
        try:
            a.send('JOIN profilealice room'); a.until('OK registered')
            b.send('JOIN profilebob room'); b.until('OK registered')
            message = base64.b64encode('자리 비움'.encode()).decode()
            a.send(f'PROFILE away {message} -')
            self.assertEqual(b.until('PROFILE profilealice '), f'PROFILE profilealice away {message} -')
            b.send('LIST'); self.assertEqual(b.until('PROFILE profilealice '), f'PROFILE profilealice away {message} -')
            a.send('PROFILE invalid - -'); a.until('ERR profile')
            a.send('PROFILE busy - -'); self.assertEqual(b.until('PROFILE profilealice '), 'PROFILE profilealice busy - -')
        finally:
            a.close(); b.close()
    def test_file_relay_and_rejection(self):
        a, b = Client(self.port), Client(self.port)
        try:
            a.send('JOIN filealice share'); a.until('OK registered')
            b.send('JOIN filebob share'); b.until('OK registered')
            content = bytes(range(256)) * 8
            digest = hashlib.sha256(content).hexdigest()
            name = base64.b64encode('한글.bin'.encode()).decode()
            a.send(f'FILE_OFFER filebob {len(content)} {digest} {name}')
            offer = b.until('FILE_OFFER ').split(); ident = offer[1]
            self.assertEqual(offer[3:], [str(len(content)), digest, name])
            a.until('FILE_SENT ')
            b.send('FILE_ACCEPT ' + ident); a.until('FILE_ACCEPT ')
            a.send('MSG 전송중'); self.assertEqual(b.until('MSG share'), 'MSG share filealice 전송중')
            received = bytearray()
            for off in range(0, len(content), 512):
                chunk = base64.b64encode(content[off:off+512]).decode()
                a.send(f'FILE_DATA {ident} {chunk}')
                received.extend(base64.b64decode(b.until('FILE_DATA ').split()[2]))
            a.send('FILE_END ' + ident); b.until('FILE_END ')
            self.assertEqual(hashlib.sha256(received).hexdigest(), digest)
            b.send('FILE_RESULT ' + ident + ' OK'); self.assertIn('OK', a.until('FILE_RESULT '))
            self.assertEqual(b.until('SHARED ').split()[1:], [name, str(len(content)), digest])
            a.send(f'FILE_OFFER filebob 0 {hashlib.sha256(b" ").hexdigest()} {name}')
            ident = b.until('FILE_OFFER ').split()[1]; a.until('FILE_SENT ')
            b.send('FILE_REJECT ' + ident); self.assertIn('rejected', a.until('FILE_STOP '))
        finally:
            a.close(); b.close()
    def test_file_empty_cancel_disconnect_and_limits(self):
        a, b = Client(self.port), Client(self.port)
        try:
            a.send('JOIN smallalice small'); a.until('OK registered')
            b.send('JOIN smallbob small'); b.until('OK registered')
            digest = hashlib.sha256(b'').hexdigest(); name = base64.b64encode(b'empty').decode()
            a.send(f'FILE_OFFER smallbob 10485761 {digest} {name}'); a.until('ERR file_offer')
            a.send(f'FILE_OFFER smallbob 0 {digest} {name}'); ident = b.until('FILE_OFFER ').split()[1]; a.until('FILE_SENT ')
            b.send('FILE_ACCEPT ' + ident); a.until('FILE_ACCEPT ')
            a.send('FILE_END ' + ident); b.until('FILE_END ')
            b.send('FILE_RESULT ' + ident + ' OK'); a.until('FILE_RESULT ')
            a.send(f'FILE_OFFER smallbob 0 {digest} {name}'); ident = b.until('FILE_OFFER ').split()[1]; a.until('FILE_SENT ')
            a.send('FILE_CANCEL ' + ident); self.assertIn('cancelled', b.until('FILE_STOP '))
            a.send(f'FILE_OFFER smallbob 0 {digest} {name}'); b.until('FILE_OFFER '); a.until('FILE_SENT ')
            a.close(); self.assertIn('disconnected', b.until('FILE_STOP '))
        finally:
            a.close(); b.close()
    def test_malformed_and_oversized(self):
        c = Client(self.port)
        try:
            c.send('invalid'); c.until('ERR registration')
        finally: c.close()
        c = Client(self.port)
        try:
            c.s.sendall(b'x' * 5000 + b'\n'); c.until('ERR registration')
        finally: c.close()

if __name__ == '__main__': unittest.main()
