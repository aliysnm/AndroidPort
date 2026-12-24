import android.media.AudioTrack;
import android.media.MediaPlayer;
import android.media.SoundPool;
import android.media.ToneGenerator;
import android.os.Looper;

public class AudioTest {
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

    public static void main(String[] args) {
        Looper.prepare();

        runCase("mediaplayer", new WorkItem() {
            public String execute() throws Exception {
                MediaPlayer p = new MediaPlayer();
                p.setDataSource("/system/media/audio/ringtones/ANDROMEDA.ogg");
                p.prepare();
                p.setVolume(0.15f, 0.15f);
                int sure = p.getDuration();
                p.start();
                Thread.sleep(800);
                int pos = p.getCurrentPosition();
                boolean playing = p.isPlaying();
                p.stop();
                p.release();
                if (sure <= 0 || pos <= 0 || !playing) {
                    throw new AssertionError("duration " + sure + " pos " + pos + " playing " + playing);
                }
                return "duration " + sure + " pos " + pos;
            }
        });

        runCase("deadline-bildirimi", new WorkItem() {
            public String execute() throws Exception {
                final boolean[] done = new boolean[1];
                MediaPlayer p = new MediaPlayer();
                p.setDataSource("/system/media/audio/ui/Effect_Tick.ogg");
                p.setOnCompletionListener(new MediaPlayer.OnCompletionListener() {
                    public void onCompletion(MediaPlayer mp) {
                        done[0] = true;
                        Looper.myLooper().quit();
                    }
                });
                p.prepare();
                p.setVolume(0.15f, 0.15f);
                p.start();
                Looper.loop();
                p.release();
                if (!done[0]) {
                    throw new AssertionError("bitmedi");
                }
                return "onResponse";
            }
        });

        runCase("soundpool", new WorkItem() {
            public String execute() throws Exception {
                SoundPool pool = new SoundPool(4, 3, 0);
                int ident = pool.load("/system/media/audio/ui/Effect_Tick.ogg", 1);
                Thread.sleep(700);
                int ioStream = pool.play(ident, 0.15f, 0.15f, 0, 0, 1f);
                Thread.sleep(300);
                pool.release();
                if (ident <= 0 || ioStream <= 0) {
                    throw new AssertionError("id " + ident + " stream " + ioStream);
                }
                return "id " + ident + " stream " + ioStream;
            }
        });

        runCase("audiotrack", new WorkItem() {
            public String execute() throws Exception {
                int span = AudioTrack.getMinBufferSize(44100, 4, 2);
                AudioTrack track = new AudioTrack(3, 44100, 4, 2, span, 1);
                track.play();
                short[] payload = new short[22050];
                for (int i = 0; i < payload.length; i++) {
                    payload[i] = (short) (3000 * Math.sin(2 * Math.PI * 440 * i / 44100));
                }
                int written = track.write(payload, 0, payload.length);
                Thread.sleep(300);
                int head = track.getPlaybackHeadPosition();
                track.stop();
                track.release();
                if (span <= 0 || written != payload.length || head <= 0) {
                    throw new AssertionError("size " + span + " written " + written + " start " + head);
                }
                return "written " + written + " start " + head;
            }
        });

        runCase("ton", new WorkItem() {
            public String execute() throws Exception {
                ToneGenerator ton = new ToneGenerator(3, 20);
                boolean onStarted = ton.startTone(5, 200);
                Thread.sleep(300);
                ton.release();
                if (!onStarted) {
                    throw new AssertionError("baslamadi");
                }
                return "caldi";
            }
        });

        System.out.println("failCount=" + failCount);
        System.exit(failCount);
    }
}
