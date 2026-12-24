import java.io.InputStream;
import java.io.OutputStream;
import java.net.ConnectException;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.HttpURLConnection;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.net.SocketTimeoutException;
import java.net.URL;
import java.nio.channels.SelectionKey;
import java.nio.channels.Selector;
import java.nio.channels.ServerSocketChannel;
import java.nio.channels.SocketChannel;

public class NetworkTest {
    private static int failCount;

    interface WorkItem {
        String execute() throws Exception;
    }

    private static void runCase(String itemName, WorkItem work) {
        try {
            System.out.println("OK " + itemName + " " + work.execute());
        } catch (Throwable t) {
            failCount++;
            System.out.println("FAIL " + itemName + " " + t);
        }
    }

    public static void main(String[] args) throws Exception {
        final InetAddress local = InetAddress.getByName("127.0.0.1");

        runCase("tcp", new WorkItem() {
            public String execute() throws Exception {
                final ServerSocket server = new ServerSocket(0, 5, local);
                Thread echoThread = new Thread() {
                    public void run() {
                        try {
                            Socket s = server.accept();
                            byte[] b = new byte[64];
                            int n = s.getInputStream().read(b);
                            s.getOutputStream().write(b, 0, n);
                            Thread.sleep(1500);
                            s.close();
                        } catch (Exception e) {
                            failCount++;
                        }
                    }
                };
                echoThread.start();
                Socket s = new Socket();
                s.connect(new InetSocketAddress(local, server.getLocalPort()), 5000);
                s.setSoTimeout(5000);
                s.setTcpNoDelay(true);
                s.getOutputStream().write("hello".getBytes("UTF-8"));
                byte[] b = new byte[64];
                int n = s.getInputStream().read(b);
                String textStr = new String(b, 0, n, "UTF-8");
                s.setSoTimeout(300);
                try {
                    s.getInputStream().read(b);
                    throw new AssertionError("data arrived while waiting for timeout");
                } catch (SocketTimeoutException expected) {
                    textStr += " +timeout";
                }
                s.close();
                echoThread.join(5000);
                server.close();
                return textStr;
            }
        });

        runCase("reddedilen", new WorkItem() {
            public String execute() throws Exception {
                Socket s = new Socket();
                try {
                    s.connect(new InetSocketAddress(local, 1), 5000);
                } catch (ConnectException expected) {
                    return "ConnectException";
                } finally {
                    s.close();
                }
                throw new AssertionError("baglandi");
            }
        });

        runCase("udp", new WorkItem() {
            public String execute() throws Exception {
                DatagramSocket a = new DatagramSocket(0, local);
                DatagramSocket b = new DatagramSocket(0, local);
                b.setSoTimeout(3000);
                byte[] payload = "udp".getBytes("UTF-8");
                a.send(new DatagramPacket(payload, payload.length, local, b.getLocalPort()));
                DatagramPacket p = new DatagramPacket(new byte[64], 64);
                b.receive(p);
                String textStr = new String(p.getData(), 0, p.getLength(), "UTF-8") + " from " + p.getPort();
                if (p.getPort() != a.getLocalPort()) {
                    throw new AssertionError(textStr);
                }
                a.close();
                b.close();
                return textStr;
            }
        });

        runCase("selector", new WorkItem() {
            public String execute() throws Exception {
                Selector selector = Selector.open();
                ServerSocketChannel server = ServerSocketChannel.open();
                server.socket().bind(new InetSocketAddress(local, 0));
                server.configureBlocking(false);
                server.register(selector, SelectionKey.OP_ACCEPT);
                SocketChannel client = SocketChannel.open();
                client.connect(new InetSocketAddress(local, server.socket().getLocalPort()));
                int itemCount = selector.select(3000);
                server.accept().close();
                client.close();
                server.close();
                selector.close();
                if (itemCount != 1) {
                    throw new AssertionError("selector " + itemCount);
                }
                return "ready";
            }
        });

        runCase("dns", new WorkItem() {
            public String execute() throws Exception {
                return InetAddress.getByName("example.com").getHostAddress();
            }
        });

        for (final String addr : new String[] { "http://example.com/", "https://example.com/" }) {
            runCase(addr, new WorkItem() {
                public String execute() throws Exception {
                    HttpURLConnection c = (HttpURLConnection) new URL(addr).openConnection();
                    c.setConnectTimeout(20000);
                    c.setReadTimeout(20000);
                    int kod = c.getResponseCode();
                    InputStream ioStream = c.getInputStream();
                    byte[] b = new byte[4096];
                    int total = 0;
                    for (int n; (n = ioStream.read(b)) > 0;) {
                        total += n;
                    }
                    ioStream.close();
                    if (kod != 200) {
                        throw new AssertionError("code " + kod);
                    }
                    return kod + " " + total + " bytes";
                }
            });
        }

        System.out.println("failCount=" + failCount);
        System.exit(failCount);
    }
}

