/* SPDX-License-Identifier: GPL-2.0-only */
package org.openbgi.port;
import java.io.*;
import java.nio.file.*;
import java.security.*;
import java.util.*;

/** Bounded identities of bytes already acquired by a scan; no game-library sweep. */
final class CompatibilityCache {
    static final int MAX_BYTES=2*1024*1024, MAX_SLICES=64;
    static final class Slice {
        final String path,hash; final long offset,size;
        Slice(String path,long offset,long size,String hash){this.path=path;this.offset=offset;this.size=size;this.hash=hash;}
    }
    final SortedMap<String,Slice> slices=new TreeMap<>();
    long bytes; boolean complete=true;
    private static String hash(byte[] data){
        try{
            byte[] digest=MessageDigest.getInstance("SHA-256").digest(data);
            StringBuilder text=new StringBuilder();for(byte b:digest)text.append(String.format(Locale.ROOT,"%02x",b&255));return text.toString();
        }catch(NoSuchAlgorithmException impossible){throw new AssertionError(impossible);}
    }
    static String config(File file)throws IOException{
        if(!file.isFile())return "absent";
        if(file.length()>256*1024)throw new IOException("Cache config limit");
        return hash(Files.readAllBytes(file.toPath()));
    }
    static String inventory(ResourceLayers layers)throws IOException{
        StringBuilder text=new StringBuilder();int[] count={0};
        for(File dir:layers.directories())metadata(dir,0,count,text);
        return hash(text.toString().getBytes(java.nio.charset.StandardCharsets.UTF_8));
    }
    private static void metadata(File dir,int depth,int[] count,StringBuilder text)throws IOException{
        if(depth>16 || ++count[0]>20000)throw new IOException("Cache inventory limit");
        if(Thread.currentThread().isInterrupted())throw new InterruptedIOException("Cancelled");
        File[] files=dir.listFiles();if(files==null)throw new IOException("Unreadable cache layer");
        Arrays.sort(files,Comparator.comparing(File::getName));
        for(File file:files){
            if(Files.isSymbolicLink(file.toPath()))continue;
            String name=file.getName().toLowerCase(Locale.ROOT);
            if(file.isDirectory()){
                if(!name.startsWith(".") && !name.equals("userdata") && !name.equals("backup"))metadata(file,depth+1,count,text);
            }else if(name.endsWith("._bp") || name.endsWith(".arc") || name.equals("games.json") || name.equals("translation.properties")){
                if(++count[0]>20000)throw new IOException("Cache inventory limit");
                text.append(file.getCanonicalPath()).append('|').append(file.length()).append('|').append(file.lastModified());
                if(name.equals("games.json") || name.equals("translation.properties")){
                    if(file.length()>256*1024)throw new IOException("Cache config limit");
                    text.append('|').append(hash(Files.readAllBytes(file.toPath())));
                }
                text.append('\n');
            }
        }
    }
    void acquired(File file,long offset,byte[] raw)throws IOException{
        if(file==null)return; // Linked containers are bound separately by SourceStamp.
        String path=file.getCanonicalPath(), key=path+"|"+offset+"|"+raw.length;
        if(slices.containsKey(key))return;
        if(slices.size()>=MAX_SLICES || raw.length>MAX_BYTES-bytes){complete=false;return;}
        slices.put(key,new Slice(path,offset,raw.length,hash(raw)));bytes+=raw.length;
    }
    void store(Properties p){
        p.setProperty("identity.complete",Boolean.toString(complete));
        p.setProperty("identity.count",Integer.toString(slices.size()));int i=0;
        for(Slice slice:slices.values()){
            String key="identity."+(i++)+".";
            p.setProperty(key+"path",slice.path);p.setProperty(key+"offset",Long.toString(slice.offset));
            p.setProperty(key+"size",Long.toString(slice.size));p.setProperty(key+"sha256",slice.hash);
        }
    }
    static boolean valid(Properties p)throws IOException{return valid(p,true);}
    static boolean valid(Properties p,boolean requireComplete)throws IOException{
        String complete=p.getProperty("identity.complete");
        if(!"true".equals(complete) && (requireComplete || !"false".equals(complete)))return false;
        try{
            int count=Integer.parseInt(p.getProperty("identity.count","-1"));long total=0;
            if(count<0 || count>MAX_SLICES)return false;
            for(int i=0;i<count;i++){
                String key="identity."+i+".",path=p.getProperty(key+"path");
                long off=Long.parseLong(p.getProperty(key+"offset","-1")),size=Long.parseLong(p.getProperty(key+"size","-1"));
                if(path==null || off<0 || size<0 || size>MAX_BYTES-total)return false;
                total+=size;File file=new File(path);
                if(!file.isFile() || Files.isSymbolicLink(file.toPath()) || off>file.length() || size>file.length()-off)return false;
                byte[] data=new byte[(int)size];
                try(RandomAccessFile in=new RandomAccessFile(file,"r")){in.seek(off);in.readFully(data);}
                if(!hash(data).equals(p.getProperty(key+"sha256")))return false;
            }
            return true;
        }catch(NumberFormatException bad){return false;}
    }
}
