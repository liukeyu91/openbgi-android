/* SPDX-License-Identifier: GPL-2.0-only */
package org.openbgi.port;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.util.*;

/** Inventories imported VM programs, never executes them or extracts archive members. */
final class ProgramCompatibility {
    static final int MAX_PROGRAM=8*1024*1024,MAX_PROGRAMS=4096,MAX_DETAILS=32;
    interface Analyzer {
        String select(String gamesJson,String profile,byte[] boot);
        int[] analyze(byte[] program);
        default String bootProduct(byte[] boot) { return ""; }
        default String manualProduct(String table,byte[] boot) { return ""; }
        default int slotFit(byte[] program) { return 0; }
    }
    interface Progress { void update(int done,int total); }
    private static final class Entry {
        final Blob blob;final String name,source;final long offset,size;
        Entry(Blob blob,String name,String source,long offset,long size){this.blob=blob;this.name=name;this.source=source;this.offset=offset;this.size=size;}
    }
    static final class Finding {
        final int opcode,kind;int occurrences;
        final List<String> locations=new ArrayList<>();
        Finding(int opcode,int kind){this.opcode=opcode;this.kind=kind;}
    }
    enum Status { UNCHECKED, RECHECK, INCOMPLETE, FINDINGS, PARTIAL, PASS }
    static final class Summary {
        final Status status;
        final int findingCount;
        Summary(Status status,int findingCount){this.status=status;this.findingCount=findingCount;}
    }
    static final int MAX_EVIDENCE=128, EVIDENCE_MAGIC=0x50354556;
    enum ProbeOutcome { NOT_RUN, NO_EVIDENCE, ALL_FAILED, CONFLICT, TIED, UNIQUE, UNREADABLE }
    static final class Evidence {
        final String analyzer="openbgi-android/static",profile,candidate,source,logicalName,sha256,phase,capability;
        final int kind,opcode,offset,value,aux,confidence,operands,width;
        Evidence(String profile,Sample sample,String phase,int[] row){
            this.profile=profile;candidate=profile;source=boundedSource(sample.entry.source);
            logicalName=boundedSource(sample.entry.name);sha256=sample.sha256;this.phase=phase;
            kind=row[0];opcode=row[1];offset=row[2];value=row[3];aux=row[4];confidence=row[5];
            operands=value;width=kind==1?0:aux;
            capability=kind==1?"conditional-display-mask":kind==2?"valid-direct-code-read":"out-of-range-code-read";
        }
    }
    static final class CandidateReason {
        final String profile;final int structuralMatches,modeMismatch,validCodeReads;
        final boolean preferred,candidate;
        CandidateReason(String profile,int matches,int mismatch,int reads,boolean preferred,boolean candidate){
            this.profile=profile;structuralMatches=matches;modeMismatch=mismatch;validCodeReads=reads;
            this.preferred=preferred;this.candidate=candidate;
        }
    }
    private static final class Sample {
        final Entry entry;final byte[] bytes;final String sha256;
        Sample(Entry entry,byte[] bytes){this.entry=entry;this.bytes=bytes;sha256=ResourceInventory.sha256(bytes);}
    }
    private static String boundedSource(String source){
        return source.length()<=480?source:source.substring(0,128)+"…"+source.substring(source.length()-350);
    }
    static final class Result {
        final CompatibilityCache cacheIdentity=new CompatibilityCache();
        String selectionSource="unresolved";
        ProbeOutcome outcome=ProbeOutcome.NOT_RUN;
        int failedAnalyses,readFailures,budgetSkips,protocolErrors,evidenceTruncated;
        long evidenceTotal;
        final List<Evidence> evidence=new ArrayList<>();
        final List<CandidateReason> candidateReasons=new ArrayList<>();
        final List<String> protocolDiagnostics=new ArrayList<>();
        String profile="",error="";int programs,checked,skipped,problems;long instructions;boolean limited;
        ArchiveLanguage language;
        final List<String> candidates=new ArrayList<>();
        final List<String> preferred=new ArrayList<>();
        int samples;
        final SortedMap<Integer,Finding> findings=new TreeMap<>();
        final List<String> problemLocations=new ArrayList<>();
        int unreadableEntries;
        final List<String> unreadablePaths=new ArrayList<>();
        Status status(){
            if(!error.isEmpty() || profile.isEmpty())return Status.INCOMPLETE;
            if(!findings.isEmpty())return Status.FINDINGS;
            if(!candidates.isEmpty() || checked==0 || skipped>0 || problems>0 || limited)return Status.PARTIAL;
            return Status.PASS;
        }
    }
    private static void cancelled()throws InterruptedIOException {
        if(Thread.currentThread().isInterrupted())throw new InterruptedIOException("检查已取消");
    }
    private static void files(File dir,int depth,List<File> out,Result r)throws IOException {
        cancelled();if(depth>16){r.limited=true;return;}
        File[] list=dir.listFiles();if(list==null)throw new IOException("无法读取游戏目录");
        Arrays.sort(list,Comparator.comparing(File::getName));
        for(File file:list){
            if(out.size()>=20000){r.limited=true;return;}
            if(Files.isSymbolicLink(file.toPath())){r.limited=true;continue;}
            if(file.isDirectory()){
                String name=file.getName();
                if(!name.startsWith(".") && !name.equalsIgnoreCase("UserData") && !name.equalsIgnoreCase("Backup"))files(file,depth+1,out,r);
            }else if(file.isFile())out.add(file);
        }
    }
    private static boolean program(String name){return name.toLowerCase(Locale.ROOT).endsWith("._bp");}
    private static List<Entry> inventory(ResourceLayers layers,Result r)throws IOException {
        Map<String,Blob> all=new LinkedHashMap<>();Map<String,String> display=new LinkedHashMap<>();
        Map<String,Long> unreadableScripts=new LinkedHashMap<>();
        if(layers.disc!=null){
            Map<String,Long> sizes=new LinkedHashMap<>();Map<String,DiscImage.Entry> named=new HashMap<>();
            for(DiscImage.Entry entry:layers.disc.entries){
                cancelled();
                String key=entry.path.toLowerCase(Locale.ROOT);
                if(!entry.directory && !entry.readable){
                    ++r.unreadableEntries;
                    if(r.unreadablePaths.size()<3)r.unreadablePaths.add(entry.path);
                    if(program(key) || key.endsWith(".arc"))unreadableScripts.put(key,entry.size);
                }
                if(!entry.file())continue;
                sizes.put(key,entry.size);named.put(key,entry);
            }
            Map<String,String> chosen=new LinkedHashMap<>();
            ArchiveLanguage.addEntries(chosen,sizes,r.language);
            for(Map.Entry<String,String> item:chosen.entrySet()){
                DiscImage.Entry entry=named.get(item.getValue());
                if(entry==null)continue;
                all.put(item.getKey(),Blob.image(layers.disc,entry));display.put(item.getKey(),item.getValue());
            }
        }
        for(File layer:layers.directories()){
            Map<String,File> foundMap=new LinkedHashMap<>();
            List<File> found=new ArrayList<>();files(layer,0,found,r);
            ArchiveLanguage.addLayer(foundMap,layer,found,r.language);
            for(Map.Entry<String,File> item:foundMap.entrySet()){
                all.put(item.getKey(),Blob.file(item.getValue()));
                display.put(item.getKey(),ArchiveLanguage.displayPath(layer,null,item.getValue()));
            }
        }
        Map<String,String> missed=new LinkedHashMap<>();
        ArchiveLanguage.addEntries(missed,unreadableScripts,r.language);
        if(!all.keySet().containsAll(missed.keySet()))r.limited=true;
        Map<String,Entry> loose=new TreeMap<>();List<Entry> entries=new ArrayList<>();
        for(Map.Entry<String,Blob> item:all.entrySet())if(program(item.getKey())){
            Blob blob=item.getValue();String source=display.get(item.getKey());
            if(loose.size()>=MAX_PROGRAMS){r.limited=true;continue;}
            loose.put(item.getKey(),new Entry(blob,source,source,0,blob.size()));
        }
        entries.addAll(loose.values());
        List<String> paths=new ArrayList<>(all.keySet());
        paths.sort(Comparator.comparingInt((String path)->path.equals("system.arc")?0:1).thenComparing(path->path));
        long budget=32L*1024*1024;int archives=0;
        for(String path:paths){
            cancelled();if(!path.endsWith(".arc"))continue;
            Blob blob=all.get(path);
            if(++archives>512 || budget<=0){r.limited=true;break;}
            try{
                long length=blob.size();
                byte[] head=blob.read(0,16);
                r.cacheIdentity.acquired(blob.nativeFile(),0,head);
                String magic=new String(head,0,12,StandardCharsets.US_ASCII);
                boolean arc20=magic.equals("BURIKO ARC20");
                if(!arc20 && !magic.equals("PackFile    ")){r.limited=true;continue;}
                int record=arc20?128:32,names=arc20?96:16;
                long count=ArchiveTextSamples.u32(head,12),bytes=count*record,base=16+bytes;
                if(count>32768 || bytes>budget || base>length){r.limited=true;continue;}
                budget-=bytes;byte[] index=blob.read(16,(int)bytes);
                r.cacheIdentity.acquired(blob.nativeFile(),16,index);
                for(int i=0;i<count;i++){
                    if((i&255)==0)cancelled();int start=i*record,end=0;
                    while(end<names && index[start+end]!=0)end++;
                    String name=new String(index,start,end,StandardCharsets.ISO_8859_1).replace('\\','/');
                    if(!program(name) || loose.containsKey(name.toLowerCase(Locale.ROOT)))continue;
                    if(entries.size()>=MAX_PROGRAMS){r.limited=true;break;}
                    long off=base+ArchiveTextSamples.u32(index,start+names),size=ArchiveTextSamples.u32(index,start+names+4);
                    String source=display.get(path)+" / "+name;
                    if(off>length || size>length-off){r.skipped++;r.limited=true;continue;}
                    entries.add(new Entry(blob,name,source,off,size));
                }
            }catch(InterruptedIOException stop){throw stop;}catch(IOException bad){r.limited=true;}
        }
        r.programs=entries.size()+r.skipped;
        return entries;
    }
    private static byte[] read(Entry entry)throws IOException { return read(entry,null); }
    private static byte[] read(Entry entry,Result result)throws IOException {
        cancelled();
        if(entry.size<16 || entry.size>MAX_PROGRAM)throw new IOException("程序大小超出检查范围");
        byte[] data=entry.blob.read(entry.offset,(int)entry.size);
        if(result!=null)result.cacheIdentity.acquired(entry.blob.nativeFile(),entry.offset,data);
        byte[] decoded=ArchiveTextSamples.decode(data,MAX_PROGRAM);cancelled();return decoded;
    }
    static File table(File game,File resources){
        File file=new File(resources,"games.json");return file.isFile()?file:new File(game,".openbgi/games.json");
    }
    static byte[] bootProgram(File game,File resources,GameSettings settings)throws IOException{
        try(ResourceLayers layers=ResourceLayers.of(game,resources)){return bootProgram(layers,settings);}
    }
    static byte[] bootProgram(ResourceLayers layers,GameSettings settings)throws IOException{
        Result result=new Result();
        result.language=layers.resolve(settings.archiveLanguage);
        Entry boot=findBoot(inventory(layers,result));
        return boot==null?null:read(boot);
    }
    private static Entry findBoot(List<Entry> entries){
        Entry nested=null;
        for(Entry entry:entries){
            if(!entry.name.equalsIgnoreCase("ipl._bp"))continue;
            String archive=entry.source.split(" / ",2)[0].replace('\\','/');
            String leaf=archive.substring(archive.lastIndexOf('/')+1);
            if(entry.source.equalsIgnoreCase("ipl._bp"))return entry;
            if(!ArchiveLanguage.logicalName(leaf).equals("system.arc"))continue;
            if(archive.equals(leaf))return entry;
            if(nested==null)nested=entry;
        }
        return nested;
    }

    // Parse every layout before using any finding or ranking hint.
    static final class Report {
        final int[] raw;final int count,codeReads,evidenceTotal,evidenceCount,evidenceStart;
        Report(int[] raw,int count,int reads,int total,int retained,int start){
            this.raw=raw;this.count=count;codeReads=reads;evidenceTotal=total;evidenceCount=retained;evidenceStart=start;
        }
        boolean decodes(){ return decodes(0); }
        boolean decodes(int headerProblems){
            if(raw[0]!=1 || raw[1]<=0 || raw[2]!=headerProblems || raw[3]!=count)return false;
            for(int i=0;i<count;i++)if(raw[7+3*i]==2)return false;
            return true;
        }
    }
    static Report parseReport(int[] raw)throws IOException {
        if(raw==null || raw.length<5)throw new IOException("分析协议：缺少头部");
        if((raw[0]!=0 && raw[0]!=1) || raw[1]<0 || raw[2]<0 || raw[3]<0 || raw[4]<0 || raw[4]>64 || raw[3]<raw[4])
            throw new IOException("分析协议：无效头部或计数");
        int count=raw[4],end=5+3*count;
        if(raw.length<end)throw new IOException("分析协议：指令记录截断");
        for(int i=0;i<count;i++){
            int at=5+3*i;
            if(raw[at]<0 || raw[at]>65535 || raw[at+1]<0 || raw[at+2]<1 || raw[at+2]>4)
                throw new IOException("分析协议：无效指令记录");
        }
        if(raw.length==end)return new Report(raw,count,0,0,0,end);
        if(raw[end]<0)throw new IOException("分析协议：负数 codeReads");
        if(raw.length==end+1)return new Report(raw,count,raw[end],0,0,end+1);
        if(raw.length<end+5)throw new IOException("分析协议：扩展头部截断");
        if(raw[end+1]!=EVIDENCE_MAGIC)throw new IOException("分析协议：未知扩展标识");
        if(raw[end+2]!=2)throw new IOException("分析协议：未知版本 "+raw[end+2]);
        int total=raw[end+3],retained=raw[end+4],start=end+5;
        if(total<0 || retained<0 || retained>MAX_EVIDENCE || total<retained || raw.length!=start+6*retained)
            throw new IOException("分析协议：证据计数或长度无效");
        int validReads=0;
        for(int i=0;i<retained;i++){
            int at=start+6*i,kind=raw[at],aux=raw[at+4],confidence=raw[at+5];
            if(kind<1 || kind>3 || raw[at+1]<0 || raw[at+1]>65535 || raw[at+2]<0 ||
                (kind==1?(aux<1 || aux>32 || confidence!=1):((aux!=1 && aux!=2 && aux!=4) || confidence!=(kind==2?2:1))))
                throw new IOException("分析协议：无效证据记录");
            if(kind==2)validReads++;
        }
        if(validReads>raw[end] || raw[end]>total || (total==retained && validReads!=raw[end]))
            throw new IOException("分析协议：有效读取计数矛盾");
        return new Report(raw,count,raw[end],total,retained,start);
    }
    private static Report analyze(Result r,Analyzer analyzer,Sample sample,String profile,String phase)throws IOException{
        cancelled();Report report;
        try{report=parseReport(analyzer.analyze(sample.bytes));}
        catch(InterruptedIOException stop){throw stop;}
        catch(IOException bad){cancelled();r.protocolErrors++;r.limited=true;
            if(r.protocolDiagnostics.size()<8)r.protocolDiagnostics.add(boundedSource(sample.entry.source)+": "+bad.getMessage());
            return null;}
        cancelled();if(!report.decodes())r.failedAnalyses++;
        r.evidenceTotal+=report.evidenceTotal;
        int dropped=report.evidenceTotal-report.evidenceCount;
        for(int i=0;i<report.evidenceCount;i++){
            if(r.evidence.size()>=MAX_EVIDENCE){dropped++;continue;}
            int at=report.evidenceStart+6*i;
            r.evidence.add(new Evidence(profile,sample,phase,Arrays.copyOfRange(report.raw,at,at+6)));
        }
        if(dropped>0){r.evidenceTruncated=(int)Math.min(Integer.MAX_VALUE,(long)r.evidenceTruncated+dropped);r.limited=true;}
        return report;
    }
    private static String sampleContainer(Entry e){
        if(!e.source.contains(" / "))return "0";
        String container=e.source.split(" / ",2)[0].replace('\\','/');
        String leaf=container.substring(container.lastIndexOf('/')+1);
        return (ArchiveLanguage.logicalName(leaf).equals("system.arc")?"0":"1")+container;
    }
    private static int sampleOrder(Entry e){
        switch(e.name.toLowerCase(Locale.ROOT)){
            case "environ._bp":return 0;
            case "title._bp":return 1;
            case "scrctrl._bp":return 2;
            default:return 3;
        }
    }
    private static List<Sample> samples(Result r,List<Entry> entries,Entry startup,byte[] boot)throws IOException{
        List<Sample> samples=new ArrayList<>();samples.add(new Sample(startup,boot));
        List<Entry> ordered=new ArrayList<>(entries);
        ordered.sort(Comparator.comparingInt(ProgramCompatibility::sampleOrder)
            .thenComparing(ProgramCompatibility::sampleContainer)
            .thenComparingLong(e->e.offset).thenComparing(e->e.name));
        int remaining=2*1024*1024,attempts=0;
        for(Entry e:ordered){
            cancelled();
            if(samples.size()>=32 || attempts>=64 || remaining<=0){r.budgetSkips++;r.limited=true;break;}
            if(e==startup || e.name.equalsIgnoreCase("ipl._bp"))continue;
            if(e.size>remaining){r.budgetSkips++;r.limited=true;continue;}
            attempts++;
            try{byte[] bytes=read(e,r);
                if(bytes.length<=remaining && bytes.length>16 && ArchiveTextSamples.u32(bytes,0)==16)samples.add(new Sample(e,bytes));
                else if(bytes.length>remaining){r.budgetSkips++;r.limited=true;}
                remaining-=Math.max((int)e.size,bytes.length);
            }catch(InterruptedIOException stop){throw stop;}catch(IOException ignored){r.readFailures++;}
        }
        return samples;
    }
    // Probe only the selected base. Evidence retained while ranking other profiles
    // can be truncated and must never supply an override for this one.
    static final class DisplayHint {
        final String sha256;
        final int offset,mask;
        DisplayHint(String sha256,int offset,int mask){this.sha256=sha256;this.offset=offset;this.mask=mask;}
    }
    static DisplayHint displayHint(ResourceLayers layers,GameSettings settings,Analyzer analyzer,DisplayHint verify)throws IOException{
        Result r=new Result();r.language=layers.resolve(settings.archiveLanguage);
        List<Entry> entries=inventory(layers,r);
        Entry startup=findBoot(entries);
        if(startup==null)throw new IOException("启动脚本已变化");
        for(Sample sample:samples(r,entries,startup,read(startup))){
            cancelled();
            if(verify!=null){
                if(sample.sha256.equals(verify.sha256) && verify.offset<sample.bytes.length-16)return verify;
                continue;
            }
            Report report=parseReport(analyzer.analyze(sample.bytes));
            if(!report.decodes())continue;
            int[] raw=report.raw;
            for(int i=0;i<report.count;i++){
                int issue=5+3*i;
                if(raw[issue]!=0x8060 || raw[issue+2]!=4)continue;
                for(int j=0;j<report.evidenceCount;j++){
                    int at=report.evidenceStart+6*j,mask=raw[at+3];
                    if(raw[at]==1 && raw[at+1]==0x8060 && raw[at+2]==raw[issue+1] &&
                        raw[at+2]<sample.bytes.length-16 && raw[at+4]==8 && mask>=256 && mask<=65535)
                        return new DisplayHint(sample.sha256,raw[at+2],mask);
                }
            }
        }
        if(verify!=null)throw new IOException("显示模式证据已变化，请重新准备启动");
        return null;
    }
    private static void suggest(Result r,List<Entry> entries,Entry startup,byte[] boot,String table,Analyzer analyzer,String[] candidateOrder)throws IOException{
        List<Sample> samples=samples(r,entries,startup,boot);
        // A translated script can keep its original declared length. Only
        // discount that one header diagnostic for a verified boot comparison.
        boolean identified = !analyzer.bootProduct(boot).isEmpty();
        int[] headerProblems = new int[samples.size()];
        if (identified) for(int i=0;i<samples.size();i++){
            byte[] bytes=samples.get(i).bytes;
            long missingTail=ArchiveTextSamples.u32(bytes,4)-(bytes.length-16);
            if(missingTail>0 && missingTail<=65536 && ArchiveTextSamples.u32(bytes,8)==0 &&
                ArchiveTextSamples.u32(bytes,12)==0) headerProblems[i]=1;
        }
        BitSet tooSmall=new BitSet(), enough=new BitSet();
        BitSet[] matches=new BitSet[samples.size()];for(int i=0;i<matches.length;i++)matches[i]=new BitSet();
        BitSet available=new BitSet(),modeMismatch=new BitSet(),codeReads=new BitSet();
        int[] missing=new int[EngineProfiles.NAMES.length];
        int[] structure=new int[EngineProfiles.NAMES.length],mismatch=new int[structure.length],reads=new int[structure.length];
        // Normalize caller order so bounded retained evidence is deterministic as well.
        Set<String> requested=new HashSet<>(Arrays.asList(candidateOrder));
        for(int index=0;index<EngineProfiles.NAMES.length;index++){
            cancelled();String name=EngineProfiles.NAMES[index];
            if(!requested.contains(name) || name.equals("auto") || !name.equals(analyzer.select(table,name,null)))continue;
            available.set(index);
            for(int i=0;i<samples.size();i++){
                Report report=analyze(r,analyzer,samples.get(i),name,"suggest");
                if(report==null || !report.decodes(headerProblems[i]))continue;
                Sample sample=samples.get(i);
                if(identified && sample.entry.name.equalsIgnoreCase("environ._bp")){
                    int fit=analyzer.slotFit(sample.bytes);
                    if(fit<0)tooSmall.set(index);
                    if(fit>0)enough.set(index);
                }
                matches[i].set(index);structure[index]++;
                for(int j=0;j<report.count;j++){
                    int kind=report.raw[7+3*j];
                    if(kind==4){modeMismatch.set(index);mismatch[index]++;}
                    if(kind==1)missing[index]++;
                }
                if(report.codeReads>0){codeReads.set(index);reads[index]=(int)Math.min(Integer.MAX_VALUE,(long)reads[index]+report.codeReads);}
            }
        }
        BitSet possible=(BitSet)available.clone();
        for(BitSet match:matches){if(match.isEmpty())continue;r.samples++;possible.and(match);}
        BitSet best=(BitSet)possible.clone();best.andNot(modeMismatch);
        if(best.isEmpty())best.or(possible);
        if(best.intersects(codeReads))best.and(codeReads);
        // Compare handler coverage only for profiles decoding the same samples.
        int minimum=Integer.MAX_VALUE;
        for(int i=best.nextSetBit(0);i>=0;i=best.nextSetBit(i+1))minimum=Math.min(minimum,missing[i]);
        for(int i=best.nextSetBit(0);i>=0;i=best.nextSetBit(i+1))if(missing[i]>minimum)best.clear(i);
        // A009 can exclude a 64-slot profile. Prefer its compatible 128-slot
        // variant to changing pointer layout if both decode the same scripts.
        enough.andNot(tooSmall);
        if(best.intersects(tooSmall) && best.intersects(enough)){
            List<String> names=Arrays.asList(EngineProfiles.NAMES);
            int base=names.indexOf("1.659"), extended=names.indexOf("1.659.8");
            boolean sameGeneration=base>=0 && extended>=0 && best.get(base) && best.get(extended)
                && tooSmall.get(base) && enough.get(extended);
            best.and(enough);
            if(sameGeneration) { best.clear(); best.set(extended); }
        }
        if(!best.equals(possible)){
            for(int i=best.nextSetBit(0);i>=0;i=best.nextSetBit(i+1))r.preferred.add(EngineProfiles.NAMES[i]);
            r.candidates.addAll(r.preferred);
        }
        boolean noEvidence=best.equals(possible) && possible.equals(available);
        if(!noEvidence){BitSet rest=(BitSet)possible.clone();if(!best.equals(possible))rest.andNot(best);
            for(int i=rest.nextSetBit(0);i>=0;i=rest.nextSetBit(i+1))r.candidates.add(EngineProfiles.NAMES[i]);}
        r.outcome=r.samples==0?(r.readFailures>0?ProbeOutcome.UNREADABLE:ProbeOutcome.ALL_FAILED):
            possible.isEmpty()?ProbeOutcome.CONFLICT:noEvidence?ProbeOutcome.NO_EVIDENCE:
            r.candidates.size()==1?ProbeOutcome.UNIQUE:ProbeOutcome.TIED;
        if(available.isEmpty())r.outcome=ProbeOutcome.NO_EVIDENCE;
        // A damaged optional module may be unreadable in every profile. A
        // decoded IPL plus an independent slot requirement can still select
        // a base; keep the incomplete module visible in the full report.
        int first=best.nextSetBit(0);
        boolean startupFit=best.cardinality()==1 && matches[0].get(first) && enough.get(first)
            && possible.intersects(tooSmall) && missing[first]==0 && !modeMismatch.get(first);
        if(r.outcome==ProbeOutcome.TIED && (r.samples==samples.size() || startupFit)
            && r.protocolErrors==0 && r.readFailures==0) r.selectionSource="compatible-base";
        for(int i=available.nextSetBit(0);i>=0;i=available.nextSetBit(i+1))
            r.candidateReasons.add(new CandidateReason(EngineProfiles.NAMES[i],structure[i],mismatch[i],reads[i],
                r.preferred.contains(EngineProfiles.NAMES[i]),r.candidates.contains(EngineProfiles.NAMES[i])));
    }
    static Result scan(File game,File resources,String preference,Analyzer analyzer,Progress progress)throws IOException{
        try(ResourceLayers layers=ResourceLayers.of(game,resources)){return scan(layers,preference,analyzer,progress);}
    }
    static Result scan(ResourceLayers layers,String preference,Analyzer analyzer,Progress progress)throws IOException{
        return scan(layers,preference,analyzer,progress,EngineProfiles.NAMES,false);
    }
    static Result resolveForLaunch(ResourceLayers layers,String preference,Analyzer analyzer)throws IOException{
        return scan(layers,preference,analyzer,(done,total)->{},EngineProfiles.NAMES,true);
    }
    static Result scan(ResourceLayers layers,String preference,Analyzer analyzer,Progress progress,String[] candidateOrder)throws IOException{
        return scan(layers,preference,analyzer,progress,candidateOrder,false);
    }
    private static Result scan(ResourceLayers layers,String preference,Analyzer analyzer,Progress progress,String[] candidateOrder,boolean resolveOnly)throws IOException{
        Result r=new Result();
        r.language=layers.resolve(GameSettings.load(layers.game).archiveLanguage);
        List<Entry> entries=inventory(layers,r);byte[] boot=null;long budget=128L*1024*1024;
        Entry startup=findBoot(entries);
        // Some older distributions keep the boot script in a differently named archive.
        if(startup==null)for(Entry entry:entries)if(entry.name.equalsIgnoreCase("ipl._bp")){
            startup=entry;break;
        }
        if(preference.equals("auto") && startup!=null){
            try{boot=read(startup,r);}catch(InterruptedIOException stop){throw stop;}catch(IOException bad){r.limited=true;r.readFailures++;r.outcome=ProbeOutcome.UNREADABLE;}
        }
        File config=table(layers.game,layers.base);
        String path=config.isFile()?config.toString():"";
        String profile=analyzer.select(path,preference,boot);
        if((profile==null || profile.isEmpty()) && boot!=null){
            suggest(r,entries,startup,boot,path,analyzer,candidateOrder);
            if(r.outcome!=ProbeOutcome.UNIQUE && !r.selectionSource.equals("compatible-base"))return r;
            // Reconfigure after probing. The last tested profile may differ.
            String base=r.candidates.get(0);
            profile=analyzer.select(path,base,null);
            if(!base.equals(profile)){r.selectionSource="unresolved";return r;}
        }
        if(profile==null || profile.isEmpty()){
            if(r.outcome==ProbeOutcome.NOT_RUN)r.outcome=r.readFailures>0?ProbeOutcome.UNREADABLE:ProbeOutcome.NO_EVIDENCE;
            return r;
        }
        if(r.outcome!=ProbeOutcome.TIED)
            r.selectionSource=!preference.equals("auto")?"manual":r.outcome==ProbeOutcome.UNIQUE?"script-probe":"game-match";
        r.profile=profile;
        if(resolveOnly)return r; // Launch resolution is bounded sampling, not a 128 MiB audit.
        int done=0;
        for(Entry entry:entries){
            cancelled();progress.update(done++,entries.size());
            if(budget<entry.size){r.skipped++;r.budgetSkips++;r.limited=true;continue;}
            try{
                byte[] data=read(entry,r);budget-=entry.size+data.length;
                if(budget<0){r.skipped++;r.budgetSkips++;r.limited=true;continue;}
                Report report=analyze(r,analyzer,new Sample(entry,data),profile,"fullscan");
                if(report==null){r.skipped++;continue;}
                int[] result=report.raw;
                if(result[0]!=1){r.skipped++;continue;}
                int count=report.count;
                r.checked++;r.instructions+=result[1];
                if(result[2]>0){
                    r.problems++;
                    if(r.problemLocations.size()<8){
                        String source=entry.source;
                        if(source.length()>480)source=source.substring(0,128)+"…"+source.substring(source.length()-350);
                        r.problemLocations.add(source);
                    }
                }
                if(result[3]>count)r.limited=true;
                for(int i=0;i<count;i++){
                    int opcode=result[5+i*3],offset=result[6+i*3],kind=result[7+i*3],key=(kind<<16)|opcode;
                    Finding finding=r.findings.get(key);
                    if(finding==null){finding=new Finding(opcode,kind);r.findings.put(key,finding);}
                    finding.occurrences++;
                    String source=entry.source;
                    if(source.length()>480)source=source.substring(0,128)+"…"+source.substring(source.length()-350);
                    if(finding.locations.size()<3)finding.locations.add(source+String.format(Locale.ROOT," @ $%08X",offset));
                }
            }catch(InterruptedIOException stop){throw stop;}catch(IOException bad){r.skipped++;r.readFailures++;}
        }
        progress.update(entries.size(),entries.size());return r;
    }
    private static String stamp(ResourceLayers layers,String preference,String version,ArchiveLanguage language)throws IOException {
        File game=layers.game;
        File patch=GamePatch.active(game),file=table(game,layers.base);
        File data=DirectGame.privateLayer(game);
        if(data==null)data=ContainerGame.data(game);
        String sourceStamp="";
        if(ContainerGame.linked(game)){
            File source=ContainerGame.requireSource(game);
            ContainerGame.SourceStamp stamp=layers.disc==null ? ContainerGame.stamp(source) : layers.disc.requireUnchanged(source);
            sourceStamp="|"+stamp.path+"|"+stamp.modified+"|"+stamp.bytes+"|"+stamp.fileKey;
        }
        GameSettings settings=GameSettings.load(game);
        return "probe6-boot-slots|openbgi-android/static|"+version+"|"+preference+"|"+file.getCanonicalPath()+"|"+file.lastModified()+"|"+file.length()+
            "|"+layers.base.getCanonicalPath()+"|"+settings.encoding+"|"+settings.archiveLanguage+
            "|"+settings.translationProfile+"|"+settings.profile+"|"+ResourceInventory.programDigest(layers)+"|"+ResourceInventory.configDigest(file)+
            (language==null?"":"|"+language.id)+(patch==null?"":"|"+patch.getName())+
            (data==null?"":"|"+new File(data,".openbgi/translation.properties").lastModified())+sourceStamp;
    }
    static void save(ResourceLayers layers,String preference,String version,Result result,String report)throws IOException {
        File game=layers.game;
        Path dir=new File(game,".openbgi").toPath();Files.createDirectories(dir);
        Properties p=new Properties();p.setProperty("stamp",stamp(layers,preference,version,result.language));
        p.setProperty("status",result.status().name());p.setProperty("findingCount",Integer.toString(result.findings.size()));
        p.setProperty("report",report);p.setProperty("appVersion",version);
        result.cacheIdentity.store(p);
        p.setProperty("analysisSource","openbgi-android/static");
        p.setProperty("selectionSource",result.selectionSource);p.setProperty("probeOutcome",result.outcome.name());
        p.setProperty("evidence.total",Long.toString(result.evidenceTotal));
        p.setProperty("evidence.retained",Integer.toString(result.evidence.size()));
        p.setProperty("evidence.dropped",Integer.toString(result.evidenceTruncated));
        int ordinal=0;
        for(Evidence e:result.evidence){
            String key="evidence."+(ordinal++)+".";
            p.setProperty(key+"profile",e.profile);p.setProperty(key+"source",e.source);
            p.setProperty(key+"logicalName",e.logicalName);p.setProperty(key+"sha256",e.sha256);
            p.setProperty(key+"phase",e.phase);p.setProperty(key+"capability",e.capability);
            p.setProperty(key+"record",e.kind+","+e.opcode+","+e.offset+","+Integer.toUnsignedString(e.value)+","+e.aux+","+e.confidence);
        }
        ordinal=0;
        for(CandidateReason reason:result.candidateReasons){
            p.setProperty("candidate."+(ordinal++),reason.profile+","+reason.structuralMatches+","+
                reason.modeMismatch+","+reason.validCodeReads+","+reason.preferred+","+reason.candidate);
        }
        Path target=dir.resolve("compatibility.properties"),temp=dir.resolve("compatibility.properties.tmp");
        try{
            try(OutputStream out=Files.newOutputStream(temp)){p.store(out,"OpenBGI static compatibility check");}
            Files.move(temp,target,StandardCopyOption.ATOMIC_MOVE,StandardCopyOption.REPLACE_EXISTING);
        }finally{Files.deleteIfExists(temp);}
    }
    static void save(File game,File resources,String preference,String version,Result result,String report)throws IOException {
        try(ResourceLayers layers=ResourceLayers.of(game,resources)){save(layers,preference,version,result,report);}
    }
    static Summary cachedSummary(File game,File resources,String preference,String version){
        try(ResourceLayers layers=ResourceLayers.summary(game,resources)){return cachedSummary(layers,preference,version);}
        catch(IOException unavailable){return new Summary(Status.RECHECK,0);}
    }
    static Summary cachedSummary(ResourceLayers layers,String preference,String version){
        File file=new File(layers.game,".openbgi/compatibility.properties");if(!file.isFile())return new Summary(Status.UNCHECKED,0);
        if(file.length()>512*1024)return new Summary(Status.RECHECK,0);
        try(InputStream in=new FileInputStream(file)){
            Properties p=new Properties();p.load(in);
            ArchiveLanguage language=layers.resolve(GameSettings.load(layers.game).archiveLanguage);
            if(!stamp(layers,preference,version,language).equals(p.getProperty("stamp")) || !CompatibilityCache.valid(p,false))return new Summary(Status.RECHECK,0);
            // A bounded identity cannot authenticate a full PASS, but remains a useful
            // explicitly partial historical observation instead of an endless rescan loop.
            if(!"true".equals(p.getProperty("identity.complete")))return new Summary(Status.PARTIAL,Integer.parseInt(p.getProperty("findingCount","0")));
            String status=p.getProperty("status");
            if(status!=null)return new Summary(Status.valueOf(status),Integer.parseInt(p.getProperty("findingCount","0")));
            String legacy=p.getProperty("summary","");
            if(legacy.equals("检查未完成"))return new Summary(Status.INCOMPLETE,0);
            if(legacy.equals("检查不完整"))return new Summary(Status.PARTIAL,0);
            if(legacy.equals("静态检查未发现缺失指令"))return new Summary(Status.PASS,0);
            String prefix="发现 ",suffix=" 种缺失或不支持的指令";
            if(legacy.startsWith(prefix)&&legacy.endsWith(suffix))
                return new Summary(Status.FINDINGS,Integer.parseInt(legacy.substring(prefix.length(),legacy.length()-suffix.length())));
            return new Summary(Status.RECHECK,0);
        }catch(IOException|IllegalArgumentException bad){return new Summary(Status.RECHECK,0);}
    }

    /** Offline CLI only: decoded programs are private temporary test resources, never release assets. */
    static void exportSnapshot(ResourceLayers layers,File output)throws IOException {
        Path target=output.toPath();
        if(Files.exists(target,LinkOption.NOFOLLOW_LINKS))throw new FileAlreadyExistsException(output.toString());
        GameSettings settings=GameSettings.load(layers.game);
        Result result=new Result();result.language=layers.resolve(settings.archiveLanguage);
        List<Entry> entries=inventory(layers,result);
        Entry boot=findBoot(entries);
        if(boot==null)for(Entry entry:entries)if(entry.name.equalsIgnoreCase("ipl._bp")){boot=entry;break;}
        final Entry startup=boot;
        entries.sort(Comparator.comparingInt((Entry e)->e==startup?-1:sampleOrder(e))
            .thenComparing(ProgramCompatibility::sampleContainer)
            .thenComparingLong(e->e.offset).thenComparing(e->e.name));
        File patch=GamePatch.active(layers.game),config=table(layers.game,layers.base);
        String configSha256="";
        if(config.isFile()){
            if(config.length()>256*1024)throw new IOException("Snapshot config limit");
            byte[] data=Files.readAllBytes(config.toPath());
            if(data.length>256*1024)throw new IOException("Snapshot config limit");
            configSha256=ResourceInventory.sha256(data);
        }
        // createDirectory also rejects a concurrently created directory or a dangling symlink.
        Files.createDirectory(target);
        int retained=0,remaining=2*1024*1024,readFailures=result.skipped,attempts=0,acquired=0;
        boolean budgetLimited=result.limited;
        StringBuilder programs=new StringBuilder();
        for(Entry entry:entries){
            cancelled();
            if(retained>=32 || remaining<=0 || attempts>=64){budgetLimited=true;break;}
            if(entry.size>MAX_PROGRAM || entry.size<16){readFailures++;continue;}
            if(entry.size>remaining){budgetLimited=true;continue;}
            attempts++;
            byte[] decoded;
            try{
                byte[] raw=entry.blob.read(entry.offset,(int)entry.size);acquired+=raw.length;
                decoded=ArchiveTextSamples.decode(raw,remaining);
            }
            catch(InterruptedIOException stop){throw stop;}
            catch(IOException bad){readFailures++;remaining-=Math.min(remaining,(int)entry.size);continue;}
            if(decoded.length>remaining){budgetLimited=true;continue;}
            String path=retained+"._bp";
            Files.write(target.resolve(path),decoded,StandardOpenOption.CREATE_NEW);
            if(retained>0)programs.append(",\n");
            programs.append("    {\"path\":").append(snapshotJson(path))
                .append(",\"logicalName\":").append(snapshotJson(snapshotSource(entry.name)))
                .append(",\"source\":").append(snapshotJson(snapshotSource(entry.source)))
                .append(",\"sha256\":").append(snapshotJson(ResourceInventory.sha256(decoded)))
                .append(",\"bytes\":").append(decoded.length).append('}');
            retained++;remaining-=Math.max((int)entry.size,decoded.length);
        }
        if(retained==0)throw new IOException("No readable programs in snapshot");
        String manifest="{\n  \"schema\":\"openbgi-program-snapshot-v1\",\n"+
            "  \"core\":\"openbgi-android/static\",\n"+
            "  \"requestedLanguage\":"+snapshotJson(settings.archiveLanguage)+",\n"+
            "  \"resolvedLanguage\":"+snapshotJson(result.language==null?"":result.language.id)+",\n"+
            "  \"patch\":"+snapshotJson(patch==null?"":snapshotSource(patch.getName()))+",\n"+
            "  \"programs\":[\n"+programs+"\n  ],\n"+
            "  \"coverage\":{\"inventoryCount\":"+result.programs+",\"retained\":"+retained+
                ",\"budgetLimited\":"+budgetLimited+",\"readFailures\":"+readFailures+
                ",\"unreadableEntries\":"+result.unreadableEntries+",\"attempts\":"+attempts+",\"acquiredBytes\":"+acquired+"},\n"+
            "  \"configSha256\":"+snapshotJson(configSha256)+"\n}\n";
        Files.write(target.resolve("manifest.json"),manifest.getBytes(StandardCharsets.UTF_8),StandardOpenOption.CREATE_NEW);
    }

    /** Keep relative provenance, reducing absolute or traversal-bearing components to their basename. */
    private static String snapshotSource(String source){
        String[] parts=source.replace('\\','/').split(" / ",-1);
        for(int i=0;i<parts.length;i++){
            String part=parts[i];
            if(part.startsWith("/") || part.indexOf(':')>=0 || Arrays.asList(part.split("/",-1)).contains(".."))
                part=part.substring(part.lastIndexOf('/')+1);
            // A colon can survive basename reduction (for example a drive-relative Windows path).
            if(part.indexOf(':')>=0)part=part.substring(part.lastIndexOf(':')+1);
            parts[i]=part;
        }
        return boundedSource(String.join(" / ",parts));
    }

    private static String snapshotJson(String value){
        StringBuilder out=new StringBuilder("\"");
        for(int i=0;i<value.length();i++){
            char c=value.charAt(i);
            if(c=='\"' || c=='\\')out.append('\\').append(c);
            else if(c<0x20 || Character.isSurrogate(c)){
                out.append("\\u");
                for(int shift=12;shift>=0;shift-=4)out.append("0123456789abcdef".charAt((c>>shift)&15));
            }else out.append(c);
        }
        return out.append('"').toString();
    }
}
