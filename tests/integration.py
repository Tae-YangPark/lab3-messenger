import base64
import socket
import subprocess

with socket.socket() as probe:
    probe.bind(('127.0.0.1', 0))
    port = probe.getsockname()[1]

server = subprocess.Popen(['./server', str(port)], stdout=subprocess.PIPE)
clients = []


class Peer:
    def __init__(self, name):
        self.sock = socket.create_connection(('127.0.0.1', port), 3)
        self.file = self.sock.makefile('rb')
        clients.append(self)
        self.send('REGISTER', name)

    def send(self, *parts):
        self.sock.sendall(('\t'.join(map(str, parts)) + '\n').encode())

    def expect(self, kind):
        for _ in range(60):
            line = self.file.readline()
            assert line, kind
            parts = line.decode().rstrip('\n').split('\t')
            if parts[0] == kind:
                return parts[1:]
            assert parts[0] in ('USERS', 'ROOMS', 'MSG'), parts
        raise AssertionError(kind)

    def close(self):
        self.file.close()
        self.sock.close()


def offer(size):
    a.send('OFFER', 'B', size, '테스트.bin')
    ident, = a.expect('PENDING')
    assert b.expect('OFFER') == [ident, '가', str(size), '테스트.bin']
    return ident


def transmit(data):
    ident = offer(len(data))
    b.send('ACCEPT', ident)
    result = bytearray()
    for i in range(0, len(data), 3072):
        assert a.expect('NEXT') == [ident]
        a.send('DATA', ident, base64.b64encode(data[i:i+3072]).decode())
        tag, chunk = b.expect('DATA')
        assert tag == ident
        result.extend(base64.b64decode(chunk))
        b.send('ACK', ident)
    a.expect('NEXT')
    a.send('END', ident)
    assert b.expect('END') == [ident]
    assert result == data
    b.send('SAVED', ident)
    for peer in (a, b):
        assert peer.expect('DONE') == [ident, '전송 완료']


try:
    assert server.stdout.readline() == b'Server ready\n'
    a = Peer('가')
    a.expect('OK')
    b = Peer('가')
    b.expect('ERROR')
    b.send('REGISTER', 'B')
    b.expect('OK')
    c = Peer('C')
    c.expect('OK')
    for peer, op, room in [(a,'CREATE','서울'), (b,'JOIN','서울'), (c,'CREATE','부산')]:
        peer.send(op, room)
        assert peer.expect('ROOM') == [room]
        peer.expect('MSG')
    a.sock.sendall(b'CH')
    a.sock.sendall('AT\t안녕하세요\nCHAT\tok\n'.encode())
    assert b.expect('MSG') == ['가', '안녕하세요']
    assert b.expect('MSG') == ['가', 'ok']
    a.send('OFFER','C',1,'x')
    a.expect('FAILED')
    c.send('CHAT','private')
    assert c.expect('MSG') == ['C','private']
    print('PASS registration, rooms, framing, UTF-8, isolation')
    transmit(b'')
    transmit(bytes(range(256))*40960)
    a.send('OFFER','B',10485761,'x')
    a.expect('FAILED')
    ident = offer(1)
    b.send('CANCEL', ident)
    a.expect('DONE')
    b.expect('DONE')
    ident = offer(123)
    b.close()
    assert a.expect('DONE')[0] == ident
    b = Peer('B')
    b.expect('OK')
    b.send('JOIN','서울')
    b.expect('ROOM')
    transmit(b'\x00\n\xff')
    b.send('LEAVE')
    assert b.expect('ROOM') == []
    print('PASS empty, 10 MiB, oversize, cancel, disconnect, reconnect, binary, leave')
finally:
    server.terminate()
    assert server.wait(timeout=4) == 0
    for peer in clients:
        peer.close()
