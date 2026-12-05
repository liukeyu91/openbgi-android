/* SPDX-License-Identifier: GPL-2.0-only */
package org.openbgi.port;

import android.app.Activity;
import android.net.Uri;
import android.webkit.*;
import java.io.*;
import java.util.Collections;
import java.util.Map;
import java.util.function.BiConsumer;
import org.json.JSONObject;

/** Offline front end for the library. Game operations are handled by the activity. */
final class LibraryScreen extends WebView {
    private static final String HOST="launcher.openbgi.invalid";
    private static final String INDEX="https://"+HOST+"/index.html";
    private volatile Map<String,File> covers=Collections.emptyMap();
    private JSONObject model;
    private boolean ready;
    private boolean closed;

    LibraryScreen(Activity activity,BiConsumer<String,String> command) {
        super(activity);
        setBackgroundColor(Ui.BG);
        WebSettings settings=getSettings();
        settings.setUseWideViewPort(true);
        settings.setJavaScriptEnabled(true);
        settings.setAllowFileAccess(false);
        settings.setAllowContentAccess(false);
        settings.setBlockNetworkLoads(true);
        addJavascriptInterface(new Object(){
            @JavascriptInterface public void send(String action,String value){
                activity.runOnUiThread(()->{if(!closed && !activity.isFinishing())command.accept(action,value);});
            }
        },"Shelf");
        setWebViewClient(new WebViewClient(){
            @Override public boolean shouldOverrideUrlLoading(WebView view,WebResourceRequest request){return true;}
            @Override public WebResourceResponse shouldInterceptRequest(WebView view,WebResourceRequest request){
                Uri uri=request.getUrl();
                String path=uri.getPath();
                if("https".equals(uri.getScheme()) && HOST.equals(uri.getHost()) && path!=null){
                    try{
                        if(path.startsWith("/cover/")){
                            File cover=covers.get(path.substring(7));
                            if(cover!=null)return new WebResourceResponse("image/jpeg",null,new FileInputStream(cover));
                        }else if(path.matches("/(index\\.html|style\\.css|shelf\\.js)")){
                            String mime=path.endsWith(".html")?"text/html":path.endsWith(".css")?"text/css":"application/javascript";
                            return new WebResourceResponse(mime,"UTF-8",
                                activity.getAssets().open("launcher"+path));
                        }
                    }catch(IOException ignored){}
                }
                return new WebResourceResponse("text/plain","UTF-8",404,"Not Found",Collections.emptyMap(),new ByteArrayInputStream(new byte[0]));
            }
            @Override public void onPageFinished(WebView view,String url){
                if(INDEX.equals(url)){ready=true;render();}
            }
        });
        loadUrl(INDEX);
    }
    void update(JSONObject next,Map<String,File> images){
        model=next;covers=images;render();
    }
    private void render(){
        if(ready && !closed && model!=null)evaluateJavascript("window.showLibrary("+model.toString()+")",null);
    }
    void closeScreen(){
        closed=true;removeJavascriptInterface("Shelf");stopLoading();
        if(getParent() instanceof android.view.ViewGroup)((android.view.ViewGroup)getParent()).removeView(this);
        destroy();
    }
}
