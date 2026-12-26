/* SPDX-License-Identifier: GPL-2.0-only */
package org.openbgi.port;
import java.io.*;
import java.nio.file.*;
import java.nio.charset.StandardCharsets;
import java.util.*;

public final class ProgramCompatibilityTest {
    static int checks;
    static void check(boolean ok){if(!ok)throw new AssertionError("check "+(checks+1));checks++;}
    static byte[] program(int opcode){
        byte[] file=new byte[18];EncodingProbeTest.put(file,0,16);EncodingProbeTest.put(file,4,2);file[16]=(byte)opcode;file[17]=0x17;return file;
    }
    static class Analyzer implements ProgramCompatibility.Analyzer {
        String table,preference;byte[] boot;int analyzed;
        public String select(String table,String preference,byte[] boot){
            this.table=table;this.preference=preference;this.boot=boot;
            return preference.equals("auto")?(boot==null?null:"1.636"):preference;
        }
        public int[] analyze(byte[] data){
            analyzed++;if(data.length<18 || data[0]!=16)return new int[]{0,0,0,0,0};
            if(data[4]>data.length-16)return new int[]{1,2,1,0,0};
            return data[16]==0x56?new int[]{1,2,0,1,1,0x56,0,1}:new int[]{1,2,0,0,0};
        }
    }
    static ProgramCompatibility.Result scan(Path dir,String profile,Analyzer a)throws Exception {
        return ProgramCompatibility.scan(dir.toFile(),dir.toFile(),profile,a,(done,total)->check(done>=0 && done<=total));
    }

    static void containerTests(Path root)throws Exception {
        File image=root.resolve("source.zip").toFile(), game=root.resolve("container-entry").toFile();
        Files.write(image.toPath(),program(0x17));
        try(DiscImage.Source source=DiscImage.parse(image,new String[]{
            "ipl._bp\t0\t18\t18\t0\t6", "blocked._bp\t0\t4\t4\t12\t0", "portrait.bmp\t0\t4\t4\t14\t0"
        })){
            ContainerGame.register(game,image,ContainerGame.Kind.ZIP,source,
                staging->ContainerGame.data(staging,source));
            try(ResourceLayers layers=ResourceLayers.ofImage(game,source)){
                ProgramCompatibility.Result result=ProgramCompatibility.scan(layers,"auto",new Analyzer(),(d,n)->{});
                check(result.checked==1 && result.unreadableEntries==2 &&
                    result.unreadablePaths.equals(Arrays.asList("blocked._bp","portrait.bmp")));
                check(result.status()==ProgramCompatibility.Status.PARTIAL);
                File data=ContainerGame.data(game);
                Files.write(data.toPath().resolve("blocked._bp"),program(0x17));
            }
            try(ResourceLayers layers=ResourceLayers.ofImage(game,source)){
                ProgramCompatibility.Result result=ProgramCompatibility.scan(layers,"auto",new Analyzer(),(d,n)->{});
                check(result.checked==2 && result.unreadableEntries==2 && result.status()==ProgramCompatibility.Status.PASS);
                ProgramCompatibility.save(layers,"auto","test",result,"2 unreadable entries");
                check(ProgramCompatibility.cachedSummary(game,game,"auto","test").status==ProgramCompatibility.Status.PASS);
                Files.write(image.toPath(),new byte[]{0},StandardOpenOption.APPEND);
                boolean rejected=false;
                try{ProgramCompatibility.save(layers,"auto","test",result,"stale report");}
                catch(IOException changed){rejected=true;}
                check(rejected);
            }
            check(ProgramCompatibility.cachedSummary(game,game,"auto","test").status==ProgramCompatibility.Status.RECHECK);
        }
    }

    static void candidateTests(Path root)throws Exception {
        Path game=Files.createDirectory(root.resolve("unknown"));
        Files.write(game.resolve("ipl._bp"),program(0x17));
        class Probe extends Analyzer {
            boolean common;int hint;
            public String select(String table,String name,byte[] data){
                preference=name;
                return name.equals("auto")?null:name;
            }
            public int[] analyze(byte[] data){
                if(data[16]==0x21)return new int[]{0,0,0,0,0};
                if(data[16]==0x22)return preference.equals("1.616")?new int[]{1,2,0,0,0}:new int[]{0,0,0,0,0};
                if(hint==1 && preference.equals("1.616"))return new int[]{1,2,0,1,1,0x8060,0,4};
                if(hint==2 && preference.equals("1.636"))return new int[]{1,2,0,0,0,1};
                if(common)return new int[]{1,2,0,0,0};
                if(preference.equals("1.636"))return super.analyze(data);
                if(preference.equals("1.616") && data[16]==0x17)return new int[]{1,2,0,1,1,0x81e0,0,3};
                if(preference.equals("1.680"))return new int[]{1,2,1,0,0};
                return new int[]{1,2,0,1,1,0x9055,0,2};
            }
        }
        Probe probe=new Probe();
        ProgramCompatibility.Result r=scan(game,"auto",probe);
        check(r.candidates.equals(Arrays.asList("1.616","1.636")) && r.profile.equals("1.616"));
        check(r.samples==1 && r.checked==1 && r.status()==ProgramCompatibility.Status.FINDINGS);
        Path undecodable=game.resolve("unreadable._bp");
        Files.write(undecodable,program(0x21));
        r=scan(game,"auto",probe);
        check(r.outcome==ProgramCompatibility.ProbeOutcome.TIED && r.profile.isEmpty() && r.selectionSource.equals("unresolved"));
        Files.delete(undecodable);
        for(int hint=1;hint<=2;hint++){
            probe.hint=hint;
            r=scan(game,"auto",probe);
            check(r.preferred.equals(Collections.singletonList("1.636")));
            check(r.candidates.equals(Arrays.asList("1.636","1.616")) && r.profile.equals("1.636"));
        }
        probe.hint=0;
        Files.write(game.resolve("title._bp"),program(0x56));
        r=scan(game,"auto",probe);
        check(r.samples==2 && r.candidates.equals(Collections.singletonList("1.636")));
        check(probe.preference.equals("1.636") && r.checked==2 && r.findings.size()==1);
        check(r.status()==ProgramCompatibility.Status.FINDINGS);
        Files.write(game.resolve("title._bp"),program(0x5d));
        r=scan(game,"auto",probe);
        check(r.checked==2 && r.status()==ProgramCompatibility.Status.PARTIAL);
        check(GameSettings.load(game.toFile()).profile.equals("auto"));
        check(scan(game,"1.616",probe).samples==0);
        Path extra=game.resolve("extra._bp");
        Files.write(extra,program(0x21));
        r=scan(game,"auto",probe);
        check(r.samples==2 && r.profile.equals("1.636") && r.skipped==1);
        Files.write(extra,program(0x22));
        r=scan(game,"auto",probe);
        check(r.candidates.isEmpty() && r.profile.isEmpty());
        Files.delete(extra);
        probe.common=true;
        check(scan(game,"auto",probe).candidates.isEmpty());
        Files.delete(game.resolve("ipl._bp"));
        check(scan(game,"auto",probe).samples==0);
        Files.write(game.resolve("legacy.arc"),EncodingProbeTest.archive(new String[]{"ipl._bp"},
            new byte[][]{program(0x17)},false));
        check(scan(game,"auto",new Analyzer()).profile.equals("1.636"));
        for(int i=0;i<40;i++)Files.write(game.resolve("extra"+i+"._bp"),program(0x17));
        check(scan(game,"auto",probe).samples==32);
    }

    static int[] v2(int reads,int total,int... rows){
        int[] result=new int[10+rows.length];
        result[0]=1;result[1]=2;result[5]=reads;result[6]=ProgramCompatibility.EVIDENCE_MAGIC;
        result[7]=2;result[8]=total;result[9]=rows.length/6;
        System.arraycopy(rows,0,result,10,rows.length);return result;
    }
    static void rejected(int[] report)throws Exception {
        try{ProgramCompatibility.parseReport(report);throw new AssertionError("Malformed protocol accepted");}
        catch(IOException expected){check(expected.getMessage().contains("协议"));}
    }
    static void evidenceTests(Path root)throws Exception {
        check(ProgramCompatibility.parseReport(new int[]{1,2,0,0,0}).decodes());
        check(ProgramCompatibility.parseReport(new int[]{1,2,0,0,0,1}).codeReads==1);
        check(ProgramCompatibility.parseReport(new int[]{1,2,0,1,1,0x8060,0,4}).decodes());
        rejected(null);rejected(new int[]{1,2,0,0});rejected(new int[]{1,2,0,0,-1});
        rejected(new int[]{1,2,0,1,1});rejected(new int[]{1,2,0,1,1,0x17,0,5});
        rejected(new int[]{1,2,0,0,0,-1});rejected(new int[]{1,2,0,0,0,0,12});
        int[] unknown=v2(0,0);unknown[7]=3;rejected(unknown);
        int[] badMagic=v2(0,0);badMagic[6]=0;rejected(badMagic);
        rejected(Arrays.copyOf(v2(0,1,1,0x8060,0,1,4,1),15));
        rejected(v2(0,0,1,0x8060,0,1,4,1));
        rejected(v2(0,1,4,0x8060,0,1,4,1));
        rejected(v2(0,1,2,0x803f,0,16,4,2));
        rejected(v2(0,1,3,0x803f,-1,16,4,1));
        rejected(v2(0,1,1,0x8060,0,1,4,2));
        check(ProgramCompatibility.parseReport(v2(1,3,1,0x8060,0,1,4,1,2,0x803f,1,16,4,2,3,0x803f,2,-1,4,1)).decodes());
        Path manual=Files.createDirectory(root.resolve("evidence-manual"));
        Files.write(manual.resolve("ipl._bp"),program(0x17));
        Analyzer evidenceAnalyzer=new Analyzer(){public int[] analyze(byte[] data){
            return v2(1,3,1,0x8060,0,1,4,1,2,0x803f,1,16,4,2,3,0x803f,2,-1,4,1);
        }};
        ProgramCompatibility.Result result=scan(manual,"1.616",evidenceAnalyzer);
        check(result.selectionSource.equals("manual") && result.outcome==ProgramCompatibility.ProbeOutcome.NOT_RUN);
        check(result.evidenceTotal==3 && result.evidence.size()==3 && result.evidenceTruncated==0);
        ProgramCompatibility.Evidence evidence=result.evidence.get(1);
        check(evidence.analyzer.equals("openbgi-android/static") && evidence.profile.equals("1.616") && evidence.candidate.equals("1.616"));
        check(evidence.source.equals("ipl._bp") && evidence.logicalName.equals("ipl._bp") && evidence.phase.equals("fullscan"));
        check(evidence.sha256.matches("[0-9a-f]{64}") && evidence.offset==1 && evidence.opcode==0x803f && evidence.width==4 && evidence.confidence==2);
        check(result.evidence.get(0).capability.equals("conditional-display-mask") && result.evidence.get(2).capability.equals("out-of-range-code-read"));
        Analyzer malformed=new Analyzer(){public int[] analyze(byte[] data){return new int[]{1,2,0,0,0,0,12};}};
        result=scan(manual,"1.616",malformed);
        check(result.protocolErrors==1 && result.checked==0 && result.skipped==1 && result.limited && !result.protocolDiagnostics.isEmpty());
        check(result.readFailures==0 && result.status()==ProgramCompatibility.Status.PARTIAL);
        Analyzer truncated=new Analyzer(){public int[] analyze(byte[] data){return v2(0,1000,1,0x8060,0,1,4,1);}};
        result=scan(manual,"1.616",truncated);
        check(result.checked==1 && result.evidence.size()==1 && result.evidenceTotal==1000 && result.evidenceTruncated==999 && result.limited);
        int[] manyRows=new int[128*6];
        for(int i=0;i<128;i++){int at=i*6;manyRows[at]=1;manyRows[at+1]=0x8060;manyRows[at+2]=i;manyRows[at+3]=1;manyRows[at+4]=4;manyRows[at+5]=1;}
        final int[] many=v2(0,200,manyRows);
        Files.write(manual.resolve("second._bp"),program(0x17));
        result=scan(manual,"1.616",new Analyzer(){public int[] analyze(byte[] data){return many;}});
        check(result.checked==2 && result.evidence.size()==128 && result.evidenceTotal==400 && result.evidenceTruncated==272 && result.limited);
        Files.delete(manual.resolve("second._bp"));
        class Probe extends Analyzer {
            int mode;
            public String select(String table,String name,byte[] bytes){preference=name;return name.equals("auto")?null:name;}
            public int[] analyze(byte[] data){
                if(mode==0)return new int[]{0,0,0,0,0};
                if(mode==1)return new int[]{1,2,0,0,0};
                boolean selected=mode==6 || preference.equals("1.616") || preference.equals("1.636");
                if(mode==3)selected=preference.equals(data[16]==0x17?"1.616":"1.636");
                if(mode==7)selected=preference.equals("1.636");
                if(mode==8 && preference.equals("1.616"))return new int[]{1,2,0,1,1,0x8060,0,4};
                if(!selected)return new int[]{1,2,0,1,1,0x9055,0,2};
                if(mode==4 && preference.equals("1.636"))return v2(1,1,2,0x803f,0,16,4,2);
                if(mode==5 && preference.equals("1.636"))return v2(0,1,3,0x803f,0,-1,4,1);
                return v2(0,1,1,0x8060,0,1,4,1);
            }
        }
        Probe probe=new Probe();
        result=scan(manual,"auto",probe);
        check(result.outcome==ProgramCompatibility.ProbeOutcome.ALL_FAILED && result.samples==0 && result.candidates.isEmpty() && result.failedAnalyses>0);
        probe.mode=1;result=scan(manual,"auto",probe);
        check(result.outcome==ProgramCompatibility.ProbeOutcome.NO_EVIDENCE && result.candidates.isEmpty());
        probe.mode=2;result=scan(manual,"auto",probe);
        check(result.outcome==ProgramCompatibility.ProbeOutcome.TIED && result.candidates.equals(Arrays.asList("1.616","1.636")));
        check(result.profile.equals("1.616") && result.selectionSource.equals("compatible-base") && result.checked==1);
        check(result.candidateReasons.stream().filter(x->x.candidate).allMatch(x->x.structuralMatches==1 && x.validCodeReads==0));
        probe.mode=7;result=scan(manual,"auto",probe);
        check(result.outcome==ProgramCompatibility.ProbeOutcome.UNIQUE && result.profile.equals("1.636") && result.selectionSource.equals("script-probe"));
        probe.mode=8;result=scan(manual,"auto",probe);
        check(result.profile.equals("1.636"));
        check(result.preferred.equals(Collections.singletonList("1.636")) && result.candidateReasons.stream().anyMatch(x->x.profile.equals("1.616") && x.modeMismatch==1));
        probe.mode=5;result=scan(manual,"auto",probe);
        check(result.preferred.isEmpty() && result.candidates.equals(Arrays.asList("1.616","1.636")));
        probe.mode=4;result=scan(manual,"auto",probe);
        check(result.preferred.equals(Collections.singletonList("1.636")) && result.candidates.equals(Arrays.asList("1.636","1.616")));
        check(result.candidateReasons.stream().anyMatch(x->x.profile.equals("1.636") && x.validCodeReads==1 && x.preferred));
        String[] reversed=EngineProfiles.NAMES.clone();Collections.reverse(Arrays.asList(reversed));
        ProgramCompatibility.Result shuffled;
        try(ResourceLayers layers=ResourceLayers.of(manual.toFile(),manual.toFile())){
            shuffled=ProgramCompatibility.scan(layers,"auto",probe,(d,n)->{},reversed);
        }
        check(result.candidates.equals(shuffled.candidates) && result.preferred.equals(shuffled.preferred) && result.outcome==shuffled.outcome);
        check(result.evidence.size()==shuffled.evidence.size() && result.evidence.get(0).profile.equals(shuffled.evidence.get(0).profile));
        Files.write(manual.resolve("title._bp"),program(0x56));probe.mode=3;
        result=scan(manual,"auto",probe);
        check(result.outcome==ProgramCompatibility.ProbeOutcome.CONFLICT && result.samples==2 && result.candidates.isEmpty());
        Path one=Files.createDirectory(root.resolve("order-one")),two=Files.createDirectory(root.resolve("order-two"));
        Files.write(one.resolve("system.arc"),EncodingProbeTest.archive(new String[]{"ipl._bp","z._bp","title._bp"},new byte[][]{program(0x17),program(0x56),program(0x56)},false));
        Files.write(two.resolve("system.arc"),EncodingProbeTest.archive(new String[]{"title._bp","z._bp","ipl._bp"},new byte[][]{program(0x56),program(0x56),program(0x17)},false));
        probe.mode=4;result=scan(one,"auto",probe);shuffled=scan(two,"auto",probe);
        check(result.candidates.equals(shuffled.candidates) && result.samples==shuffled.samples && result.outcome==shuffled.outcome);
        check(result.evidence.get(1).logicalName.equals(shuffled.evidence.get(1).logicalName) && result.evidence.get(1).sha256.equals(shuffled.evidence.get(1).sha256));
        for(int i=0;i<40;i++)Files.write(manual.resolve("extra"+i+"._bp"),program(0x17));
        probe.mode=6;
        result=scan(manual,"auto",probe);
        check(result.samples==32 && result.budgetSkips>0 && result.evidence.size()<=ProgramCompatibility.MAX_EVIDENCE);
        check(result.evidenceTotal==result.evidence.size()+result.evidenceTruncated);
        Path unreadable=Files.createDirectory(root.resolve("unreadable-probe"));Files.write(unreadable.resolve("ipl._bp"),new byte[]{1});
        result=scan(unreadable,"auto",probe);
        check(result.outcome==ProgramCompatibility.ProbeOutcome.UNREADABLE && result.readFailures==1);
    }

    static void tests(Path root)throws Exception {
        ProgramCompatibility.Result platform=new ProgramCompatibility.Result();platform.profile="1.616";
        platform.findings.put(0x381e0,new ProgramCompatibility.Finding(0x81e0,3));
        check(platform.status()==ProgramCompatibility.Status.FINDINGS && platform.findings.get(0x381e0).kind==3);
        Path game=Files.createDirectory(root.resolve("game"));Files.createDirectory(game.resolve("Archive"));
        byte[] archive=EncodingProbeTest.archive(new String[]{"ipl._bp","scrgrp7._bp"},
            new byte[][]{EncodingProbeTest.dsc(program(0x17)),EncodingProbeTest.dsc(program(0x56))},true);
        Path arc=game.resolve("Archive/System.ARC");Files.write(arc,archive);Analyzer a=new Analyzer();
        ProgramCompatibility.Result result=scan(game,"auto",a);
        check(result.programs==2 && result.checked==2 && result.findings.size()==1);
        check(result.profile.equals("1.636") && result.instructions==4);
        check(Arrays.equals(a.boot,program(0x17)) && a.preference.equals("auto"));
        ProgramCompatibility.Finding missing=result.findings.get(0x10056);
        check(missing!=null && missing.locations.get(0).contains("scrgrp7._bp") && missing.locations.get(0).endsWith("$00000000"));
        check(Arrays.equals(archive,Files.readAllBytes(arc)));
        Files.write(game.resolve("scrgrp7._bp"),program(0x5d));result=scan(game,"auto",new Analyzer());
        check(result.programs==2 && result.checked==2 && result.findings.isEmpty());
        check(result.status()==ProgramCompatibility.Status.PASS);
        Path hidden=Files.createDirectory(game.resolve(".openbgi"));Files.write(hidden.resolve("ignored._bp"),program(0x56));
        Path saves=Files.createDirectory(game.resolve("UserData"));Files.write(saves.resolve("ignored._bp"),program(0x56));
        result=scan(game,"auto",new Analyzer());check(result.programs==2 && result.findings.isEmpty());
        ProgramCompatibility.save(game.toFile(),game.toFile(),"auto","test-build",result,"Localized report");
        check(ProgramCompatibility.cachedSummary(game.toFile(),game.toFile(),"auto","test-build").status==result.status());
        check(ProgramCompatibility.cachedSummary(game.toFile(),game.toFile(),"auto","other-build").status==ProgramCompatibility.Status.RECHECK);
        check(ProgramCompatibility.cachedSummary(game.toFile(),game.toFile(),"1.616","test-build").status==ProgramCompatibility.Status.RECHECK);
        Path cached=hidden.resolve("compatibility.properties");
        Properties legacy=new Properties();
        try(InputStream in=Files.newInputStream(cached)){legacy.load(in);}
        legacy.remove("status");legacy.remove("findingCount");
        legacy.setProperty("summary","发现 6 种缺失或不支持的指令");
        try(OutputStream out=Files.newOutputStream(cached)){legacy.store(out,null);}
        ProgramCompatibility.Summary old=ProgramCompatibility.cachedSummary(game.toFile(),game.toFile(),"auto","test-build");
        check(old.status==ProgramCompatibility.Status.FINDINGS && old.findingCount==6);
        Files.write(game.resolve("games.json"),"{}".getBytes(StandardCharsets.UTF_8));a=new Analyzer();scan(game,"auto",a);
        check(a.table.equals(game.resolve("games.json").toString()));
        check(ProgramCompatibility.cachedSummary(game.toFile(),game.toFile(),"auto","test-build").status==ProgramCompatibility.Status.RECHECK);
        Files.write(hidden.resolve("compatibility.properties"),"bad=\\uZZZZ".getBytes(StandardCharsets.US_ASCII));
        check(ProgramCompatibility.cachedSummary(game.toFile(),game.toFile(),"auto","test-build").status==ProgramCompatibility.Status.RECHECK);
        Path empty=Files.createDirectory(root.resolve("empty"));result=scan(empty,"auto",new Analyzer());
        check(result.checked==0 && result.profile.isEmpty() && result.status()==ProgramCompatibility.Status.INCOMPLETE);
        result=scan(empty,"1.636",new Analyzer());check(result.status()==ProgramCompatibility.Status.PARTIAL);
        Path broken=Files.createDirectory(root.resolve("broken"));Files.write(broken.resolve("bad._bp"),new byte[]{1});
        result=scan(broken,"1.636",new Analyzer());check(result.skipped==1 && result.programs==1 && result.checked==0);
        try(RandomAccessFile file=new RandomAccessFile(broken.resolve("large._bp").toFile(),"rw")){file.setLength(ProgramCompatibility.MAX_PROGRAM+1L);}
        result=scan(broken,"1.636",new Analyzer());check(result.skipped==2 && result.programs==2);
        Files.write(broken.resolve("invalid.arc"),new byte[]{1,2,3});result=scan(broken,"1.636",new Analyzer());check(result.limited);
        Path pack=Files.createDirectory(root.resolve("pack"));Files.write(pack.resolve("system.arc"),EncodingProbeTest.archive(new String[]{"ipl._bp"},new byte[][]{program(0x17)},false));
        check(scan(pack,"auto",new Analyzer()).checked==1);
        Path shortened=Files.createDirectory(root.resolve("shortened"));byte[] shortFile=program(0x17);
        EncodingProbeTest.put(shortFile,4,32);Files.write(shortened.resolve("shortened._bp"),shortFile);
        result=scan(shortened,"1.636",new Analyzer());
        check(result.checked==1 && result.skipped==0 && result.problems==1 && result.findings.isEmpty());
        check(result.problemLocations.get(0).contains("shortened._bp"));
        check(result.status()==ProgramCompatibility.Status.PARTIAL);
        Thread.currentThread().interrupt();
        try{scan(game,"auto",new Analyzer());throw new AssertionError("Cancellation ignored");}catch(InterruptedIOException expected){checks++;}finally{Thread.interrupted();}
        Path config=Files.createDirectory(root.resolve("external-entry"));
        result=ProgramCompatibility.scan(config.toFile(),game.toFile(),"1.616",new Analyzer(),(done,total)->{});
        check(result.profile.equals("1.616") && result.checked==2);
        ProgramCompatibility.save(config.toFile(),game.toFile(),"1.616","test",result,"Localized report");
        check(Files.isRegularFile(config.resolve(".openbgi/compatibility.properties")) && !Files.exists(config.resolve(".openbgi/compatibility.properties.tmp")));
        candidateTests(root);
        containerTests(root);
        evidenceTests(root);
        System.out.println("Program compatibility: "+checks+" checks passed");
    }
    public static void main(String[] args)throws Exception {
        Path root=Files.createTempDirectory("openbgi-compat-");
        try{tests(root);}finally{try(java.util.stream.Stream<Path> files=Files.walk(root)){files.sorted(Comparator.reverseOrder()).forEach(p->{try{Files.delete(p);}catch(IOException e){throw new UncheckedIOException(e);}});}}
    }
}
