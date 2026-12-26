/* SPDX-License-Identifier: GPL-2.0-only */
package org.openbgi.port;
import android.app.*;
import android.widget.*;
import android.view.*;
import java.io.*;
import java.util.*;

final class EncodingPreview {
    static void show(Activity a,File game,File resources,ArchiveLanguage language,java.util.function.Consumer<String> selected){
        LinearLayout box=new LinearLayout(a);box.setOrientation(LinearLayout.VERTICAL);
        int pad=(int)(16*a.getResources().getDisplayMetrics().density);box.setPadding(pad,0,pad,0);
        ScrollView scroll=new ScrollView(a);scroll.addView(box);
        TextView status=Ui.text(a,a.getString(R.string.encoding_sampling),14,Ui.MUTED,false);box.addView(status);
        final Thread[] worker=new Thread[1];
        AlertDialog dialog=new AlertDialog.Builder(a).setTitle(a.getString(R.string.encoding_preview)).setView(scroll).setNegativeButton(a.getString(R.string.cancel),null).create();
        dialog.setOnDismissListener(d->{if(worker[0]!=null)worker[0].interrupt();});dialog.show();Ui.style(dialog);
        worker[0]=new Thread(()->{
            try(ResourceLayers layers=ResourceLayers.of(game,resources)){
                ArchiveTextSamples.Result samples=ArchiveTextSamples.scan(layers,language);
                EncodingDetector.Result result=EncodingDetector.analyze(samples.samples);
                a.runOnUiThread(()->{
                    if(!dialog.isShowing() || a.isDestroyed())return;
                    String recommended=language==null?result.recommended:language.encoding;
                    status.setText(language==null?AppMessages.encodingAdvice(a,result):
                        a.getString(R.string.encoding_detected,AppMessages.encodingName(recommended)));
                    android.util.Log.i("OpenBGI","EncodingProbe: "+result.summary()+"; archives="+samples.archives+" skipped="+samples.skipped);
                    List<ArchiveTextSamples.Sample> preview=EncodingDetector.previewSamples(samples.samples);
                    int show=preview.size();
                    if(show>0){
                        Spinner source=new Spinner(a);String[] names=new String[show];
                        for(int i=0;i<show;i++)names[i]=a.getString(R.string.encoding_sample,i+1,preview.get(i).source);
                        ArrayAdapter<String> adapter=new ArrayAdapter<>(a,android.R.layout.simple_spinner_item,names);
                        adapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);source.setAdapter(adapter);box.addView(source);
                        String[] encodings={"sjis","gbk","utf8","big5"};
                        source.setMinimumHeight(Ui.dp(a,48));
                        TextView[] texts = new TextView[encodings.length];
                        for (int i=0;i<encodings.length;i++) {
                            String encoding = encodings[i];
                            boolean suggested = encoding.equals(recommended);
                            LinearLayout card = Ui.column(a);
                            card.setBackground(Ui.shape(a,Ui.PAPER,18));
                            card.setPadding(pad,pad,pad,pad);
                            texts[i] = Ui.text(a,"",15,Ui.INK,false);
                            texts[i].setTextIsSelectable(true);
                            card.addView(texts[i]);
                            Ui.space(card,10);
                            String label = a.getString(suggested ? R.string.encoding_select_recommended :
                                R.string.encoding_select,AppMessages.encodingName(encoding));
                            card.addView(Ui.button(a,label,suggested,() -> {
                                selected.accept(encoding);
                                dialog.dismiss();
                            }));
                            box.addView(card);
                            Ui.space(box,10);
                        }
                        source.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener(){
                            public void onNothingSelected(AdapterView<?> p){}
                            public void onItemSelected(AdapterView<?> p,View view,int at,long id){
                                for(int enc=0;enc<texts.length;enc++)texts[enc].setText(AppMessages.encodingPreview(a,preview.get(at).bytes,enc));
                            }
                        });
                    }
                });
            }catch(IOException error){a.runOnUiThread(()->{if(dialog.isShowing())status.setText(a.getString(R.string.encoding_sampling_failed,error.getMessage()));});}
        },"OpenBGI-EncodingProbe");worker[0].start();
    }
}
