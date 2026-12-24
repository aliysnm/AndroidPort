package android.webkit;

public class WebView extends android.view.ViewGroup {
    public WebView(android.content.Context ctx) { super(ctx); }
    public WebSettings getSettings() { throw new RuntimeException(); }
    public void addJavascriptInterface(Object obj, String itemName) { throw new RuntimeException(); }
    public void loadDataWithBaseURL(String baseUrl, String payload, String kind, String encodingVal, String history) { throw new RuntimeException(); }
}
