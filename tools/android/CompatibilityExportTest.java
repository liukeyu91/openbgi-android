/* SPDX-License-Identifier: GPL-2.0-only */
package org.openbgi.port;

import java.io.*;
import java.lang.reflect.*;
import java.nio.charset.StandardCharsets;
import java.util.*;
import java.util.zip.*;

/** Pure Java regression checks; no Android runtime or native analyzer required. */
public final class CompatibilityExportTest {
    private static int checks;
    private static final String SECRET="C:/Users/SECRET/private", TEXT="DIALOGUE_SENTINEL_台词",
        SAVE="SAVE_GDB_BYTES_SENTINEL", RESOURCE="RESOURCE_BYTES_SENTINEL";
    private static final String HASH="0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    private static void check(boolean ok){if(!ok)throw new AssertionError("export check "+(checks+1));checks++;}
    private static void set(Object object,String name,Object value)throws Exception {
        Field field=object.getClass().getDeclaredField(name);field.setAccessible(true);field.set(object,value);
    }
    private static ProgramCompatibility.Evidence evidence(String hash)throws Exception {
        // Exercise the production Evidence constructor while injecting private provenance afterwards.
        Class<?> entryClass=Class.forName("org.openbgi.port.ProgramCompatibility$Entry");
        Constructor<?> entry=entryClass.getDeclaredConstructors()[0];entry.setAccessible(true);
        Object e=entry.newInstance(null,SECRET+"/original._bp",SECRET+"/source.arc",0L,18L);
        Class<?> sampleClass=Class.forName("org.openbgi.port.ProgramCompatibility$Sample");
        Constructor<?> sample=sampleClass.getDeclaredConstructors()[0];sample.setAccessible(true);
        Object s=sample.newInstance(e,ProgramCompatibilityTest.program(0x17));
        Constructor<ProgramCompatibility.Evidence> ctor=ProgramCompatibility.Evidence.class.getDeclaredConstructor(String.class,sampleClass,String.class,int[].class);
        ctor.setAccessible(true);
        ProgramCompatibility.Evidence result=ctor.newInstance("1.69/444",s,"fullscan",new int[]{3,0x803f,123,-1,4,1});
        set(result,"sha256",hash);set(result,"logicalName",SECRET+TEXT+SAVE+RESOURCE);
        set(result,"source",SECRET+TEXT+SAVE+RESOURCE);return result;
    }
    private static ProgramCompatibility.Result hostile()throws Exception {
        ProgramCompatibility.Result r=new ProgramCompatibility.Result();
        r.profile=SECRET;r.selectionSource=SECRET+TEXT;r.error=SECRET+TEXT+SAVE+RESOURCE;
        r.outcome=ProgramCompatibility.ProbeOutcome.CONFLICT;r.programs=9;r.checked=7;r.instructions=9876543210L;
        r.candidates.addAll(Arrays.asList("1.69/444",SECRET,"/absolute","../parent","a/../b","C:relative","\\\\server\\secret","quote\"\\\n\u0000\ud800"));
        r.preferred.addAll(r.candidates);r.candidateReasons.add(new ProgramCompatibility.CandidateReason(SECRET+TEXT,5,2,3,true,false));
        r.candidateReasons.add(new ProgramCompatibility.CandidateReason("1.69/444",6,1,4,false,true));
        r.problemLocations.add(SECRET);r.unreadablePaths.add(SECRET);r.protocolDiagnostics.add(TEXT+SAVE+RESOURCE);
        for(int i=0;i<70;i++){
            ProgramCompatibility.Finding f=new ProgramCompatibility.Finding(i,3);f.occurrences=i+1;
            f.locations.add(SECRET+TEXT+SAVE+RESOURCE);r.findings.put(i,f);
        }
        ProgramCompatibility.Evidence e=evidence(HASH);
        for(int i=0;i<130;i++)r.evidence.add(e);
        r.evidence.set(1,evidence(SECRET+TEXT));
        ProgramCompatibility.Evidence bad=evidence(HASH);set(bad,"phase",SECRET);set(bad,"capability",TEXT);
        set(bad,"profile",SECRET);set(bad,"candidate",SECRET);r.evidence.set(2,bad);
        r.evidenceTotal=200;r.evidenceTruncated=70;
        r.cacheIdentity.slices.put(SECRET,new CompatibilityCache.Slice(SECRET+SAVE+RESOURCE,23,45,HASH));
        r.cacheIdentity.bytes=45;return r;
    }
    private static final class Sink extends ByteArrayOutputStream {
        boolean closed,flushed;
        public void close(){closed=true;}
        public void flush(){flushed=true;}
    }
    private static byte[] write(ProgramCompatibility.Result r,String build)throws Exception {
        Sink sink=new Sink();CompatibilityExport.write(sink,r,build);
        check(!sink.closed && sink.flushed);return sink.toByteArray();
    }
    private static Map<String,Object> unpack(byte[] bytes)throws Exception {
        Map<String,Object> entries=new LinkedHashMap<>();
        try(ZipInputStream zip=new ZipInputStream(new ByteArrayInputStream(bytes))){
            ZipEntry entry;while((entry=zip.getNextEntry())!=null){
                check(entry.getTime()==0L);check(!entries.containsKey(entry.getName()));
                ByteArrayOutputStream body=new ByteArrayOutputStream();byte[] buffer=new byte[4096];int n;
                while((n=zip.read(buffer))!=-1)body.write(buffer,0,n);
                String text=new String(body.toByteArray(),StandardCharsets.UTF_8);
                for(String secret:new String[]{SECRET,TEXT,SAVE,RESOURCE,"original._bp","source.arc","C:relative","server"})check(!text.contains(secret));
                for(String key:new String[]{"\"source\"","\"locations\"","\"problemLocations\"","\"unreadablePaths\"","\"error\"","\"protocolDiagnostics\"","\"path\""})check(!text.contains(key));
                entries.put(entry.getName(),new Json(text).parse());
            }
        }
        check(new ArrayList<>(entries.keySet()).equals(Arrays.asList("manifest.json","compatibility.json")));
        return entries;
    }
    @SuppressWarnings("unchecked")
    private static void tests()throws Exception {
        ProgramCompatibility.Result r=hostile();byte[] first=write(r,SECRET+TEXT);
        check(Arrays.equals(first,write(r,SECRET+TEXT)));
        Map<String,Object> zip=unpack(first),manifest=(Map<String,Object>)zip.get("manifest.json"),report=(Map<String,Object>)zip.get("compatibility.json");
        check(manifest.get("schema").equals(1L) && manifest.get("redaction") instanceof Map);
        check(report.get("core").equals("openbgi-android/static") && report.get("build").equals("redacted"));
        check(report.get("profile").equals("redacted") && report.get("selectionSource").equals("redacted"));
        check(report.get("outcome").equals("CONFLICT") && report.get("status").equals("INCOMPLETE"));
        List<Object> candidates=(List<Object>)report.get("candidates");check(candidates.get(0).equals("1.69/444"));
        for(int i=1;i<candidates.size();i++)check(candidates.get(i).equals("redacted"));
        Map<String,Object> counts=(Map<String,Object>)report.get("counts");
        check(counts.get("instructions").equals(9876543210L));
        check(counts.get("evidenceTotal").equals(200L) && counts.get("evidenceExported").equals(128L) && counts.get("evidenceOmitted").equals(2L));
        check(counts.get("findingsOmitted").equals(6L));
        List<Object> evidence=(List<Object>)report.get("evidence");check(evidence.size()==128);
        Map<String,Object> e=(Map<String,Object>)evidence.get(0);
        check(e.get("value").equals(4294967295L) && e.get("opcode").equals(32831L) && e.get("offset").equals(123L));
        check(e.get("sha256").equals(HASH) && e.get("logicalName").equals("script-0123456789abcdef._bp"));
        check(((Map<String,Object>)evidence.get(1)).get("logicalName").equals("script-1._bp"));
        check(((Map<String,Object>)evidence.get(2)).get("phase").equals("redacted"));
        check(((List<?>)report.get("findings")).size()==64);
        Map<String,Object> identity=(Map<String,Object>)report.get("identity");
        Map<String,Object> slice=(Map<String,Object>)((List<?>)identity.get("slices")).get(0);
        check(slice.get("sha256").equals(HASH) && slice.get("offset").equals(23L) && slice.get("size").equals(45L));
        check(((Map<?,?>)((List<?>)report.get("candidateReasons")).get(1)).get("profile").equals("1.69/444"));
        r.profile="1.69/444";r.selectionSource="script-probe";
        report=(Map<String,Object>)unpack(write(r,"1.0.3")).get("compatibility.json");check(report.get("build").equals("1.0.3"));
        // Directly verify the escaper, including every control, slash, quote and lone surrogate.
        Method json=CompatibilityExport.class.getDeclaredMethod("json",String.class);json.setAccessible(true);
        StringBuilder hostile=new StringBuilder("\"\\/");for(int i=0;i<32;i++)hostile.append((char)i);hostile.append('\ud800').append('\udfff').append('中');
        String escaped=(String)json.invoke(null,hostile.toString());check(new Json(escaped).parse().equals(hostile.toString()));
        for(int i=0;i<escaped.length();i++)check(escaped.charAt(i)>=32 && !Character.isSurrogate(escaped.charAt(i)));
    }
    /** Small independent strict JSON reader: rejects trailing tokens, raw controls and invalid escapes. */
    private static final class Json {
        final String text;int at;
        Json(String text){this.text=text;}
        Object parse(){Object value=value();space();if(at!=text.length())throw new AssertionError("trailing JSON");return value;}
        void space(){while(at<text.length() && " \r\n\t".indexOf(text.charAt(at))>=0)at++;}
        boolean take(char c){space();if(at<text.length() && text.charAt(at)==c){at++;return true;}return false;}
        void need(char c){if(!take(c))throw new AssertionError("expected "+c+" at "+at);}
        Object value(){
            space();if(at>=text.length())throw new AssertionError("missing JSON");char c=text.charAt(at);
            if(c=='"')return string();
            if(take('{')){Map<String,Object> map=new LinkedHashMap<>();if(take('}'))return map;do{space();String key=string();need(':');if(map.containsKey(key))throw new AssertionError("duplicate key");map.put(key,value());}while(take(','));need('}');return map;}
            if(take('[')){List<Object> list=new ArrayList<>();if(take(']'))return list;do{list.add(value());}while(take(','));need(']');return list;}
            for(String literal:new String[]{"true","false","null"})if(text.startsWith(literal,at)){at+=literal.length();return literal.equals("null")?null:Boolean.valueOf(literal);}
            int start=at;if(text.charAt(at)=='-')at++;if(at>=text.length())throw new AssertionError("number");
            if(text.charAt(at)=='0')at++;else{int digits=at;while(at<text.length() && text.charAt(at)>='0' && text.charAt(at)<='9')at++;if(digits==at)throw new AssertionError("number");}
            return Long.valueOf(text.substring(start,at));
        }
        String string(){
            need('"');StringBuilder b=new StringBuilder();while(at<text.length()){
                char c=text.charAt(at++);if(c=='"')return b.toString();if(c<32)throw new AssertionError("raw control");
                if(c!='\\'){b.append(c);continue;}if(at==text.length())throw new AssertionError("escape");c=text.charAt(at++);
                if(c=='u'){int n=0;for(int i=0;i<4;i++){if(at==text.length())throw new AssertionError("unicode");char h=text.charAt(at++);int digit="0123456789abcdef".indexOf(Character.toLowerCase(h));if(digit<0)throw new AssertionError("unicode");n=n*16+digit;}b.append((char)n);}
                else{int index="\"\\/bfnrt".indexOf(c);if(index<0)throw new AssertionError("escape");b.append("\"\\/\b\f\n\r\t".charAt(index));}
            }throw new AssertionError("unterminated string");
        }
    }
    public static void main(String[] args)throws Exception {
        tests();
        if(args.length>0)try(OutputStream out=new FileOutputStream(args[0])){CompatibilityExport.write(out,hostile(),"1.0.3");}
        System.out.println("Compatibility export: "+checks+" checks passed");
    }
}
