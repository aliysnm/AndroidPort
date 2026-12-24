package org.androidport.test;

import android.app.Activity;
import android.media.ToneGenerator;
import android.os.Bundle;
import android.view.View;
import android.view.ViewGroup;
import android.webkit.JavascriptInterface;
import android.webkit.WebView;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.net.HttpURLConnection;
import java.net.URL;

public class MainActivity extends Activity {
    private int counter;
    private ToneGenerator ton;

    private TextView textItem(LinearLayout upper, String textStr) {
        TextView t = new TextView(this);
        t.setText(textStr);
        t.setTextSize(32);
        t.setTextColor(0xffffffff);
        t.setGravity(17);
        upper.addView(t);
        return t;
    }

    @Override
    protected void onCreate(Bundle status) {
        super.onCreate(status);
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(1);
        box.setGravity(17);
        box.setBackgroundColor(0xff20242c);
        textItem(box, "AndroidPort test app");
        final TextView tapCountView = textItem(box, "Taps: 0");
        final TextView net = textItem(box, "HTTPS: waiting");
        Button btn = new Button(this);
        btn.setText("Dokun");
        btn.setTextSize(32);
        ton = new ToneGenerator(3, 30);
        btn.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) {
                counter++;
                tapCountView.setText("Taps: " + counter);
                ton.startTone(24, 120);
            }
        });
        box.addView(btn);
        WebView web = new WebView(this);
        web.getSettings().setJavaScriptEnabled(true);
        web.addJavascriptInterface(new Object() {
            @JavascriptInterface
            public String greet(String itemName) {
                return "Hello from Java, " + itemName;
            }
        }, "app");
        web.loadDataWithBaseURL("https://test.local/",
                "<meta charset=utf-8><body style='margin:0;background:#fff;font:28px sans-serif;text-align:center'>"
                        + "<p id=p>WebView: waiting</p><input id=k style='font-size:28px' placeholder='type here'>"
                        + "<br><br><button style='font-size:28px' onclick=\"alert('Alert box')\">Open alert</button>"
                        + "<script>document.getElementById('p').textContent=app.greet('page')</script>",
                "text/html", "utf-8", null);
        box.addView(web, new ViewGroup.LayoutParams(-1, 320));
        setContentView(box);
        new Thread() {
            public void run() {
                String retVal;
                try {
                    HttpURLConnection c = (HttpURLConnection) new URL("https://example.com/").openConnection();
                    retVal = "HTTPS: " + c.getResponseCode();
                    c.disconnect();
                } catch (Exception e) {
                    retVal = "HTTPS: " + e.getClass().getSimpleName();
                }
                final String textStr = retVal;
                runOnUiThread(new Runnable() {
                    public void run() {
                        net.setText(textStr);
                    }
                });
            }
        }.start();
    }
}
