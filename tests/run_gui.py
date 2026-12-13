import socket
import subprocess

with socket.socket() as sock:
    sock.bind(('127.0.0.1', 0))
    port = str(sock.getsockname()[1])
process = subprocess.Popen(['./server', port], stdout=subprocess.PIPE)
try:
    assert process.stdout.readline() == b'Server ready\n'
    subprocess.run(['./gui-check', port], timeout=20, check=True)
finally:
    process.terminate()
    process.wait(timeout=4)
