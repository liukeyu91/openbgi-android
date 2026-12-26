/* SPDX-License-Identifier: GPL-2.0-only */
package org.openbgi.port;
import java.io.*;
import java.nio.file.*;
import java.nio.file.attribute.FileTime;
import java.util.*;
public final class CompatibilityCacheTest {
    static int checks;
    static void check(boolean ok){if(!ok)throw new AssertionError("cache check "+checks);checks++;}
    public static void main(String[] args)throws Exception{
        Path root=Files.createTempDirectory("openbgi-cache-");
        try{
            Path file=root.resolve("ipl._bp");byte[] raw=ProgramCompatibilityTest.program(0x17);Files.write(file,raw);
            CompatibilityCache identity=new CompatibilityCache();identity.acquired(file.toFile(),0,raw);
            Properties p=new Properties();identity.store(p);check(CompatibilityCache.valid(p));
            FileTime time=Files.getLastModifiedTime(file);raw[16]=0x56;Files.write(file,raw);Files.setLastModifiedTime(file,time);
            check(!CompatibilityCache.valid(p));
            identity=new CompatibilityCache();identity.acquired(file.toFile(),0,raw);p=new Properties();identity.store(p);
            check(CompatibilityCache.valid(p));
            Files.move(file,root.resolve("renamed._bp"));check(!CompatibilityCache.valid(p));
            identity=new CompatibilityCache();identity.acquired(root.resolve("renamed._bp").toFile(),0,new byte[CompatibilityCache.MAX_BYTES+1]);
            p=new Properties();identity.store(p);check(!CompatibilityCache.valid(p));
            Path config=root.resolve("settings-game");Files.createDirectory(config);
            Files.write(config.resolve("ipl._bp"),ProgramCompatibilityTest.program(0x17));
            ProgramCompatibility.Result result=ProgramCompatibility.scan(config.toFile(),config.toFile(),"1.659",new ProgramCompatibilityTest.Analyzer(),(d,n)->{});
            ProgramCompatibility.save(config.toFile(),config.toFile(),"1.659","test",result,"report");
            check(ProgramCompatibility.cachedSummary(config.toFile(),config.toFile(),"1.659","test").status==ProgramCompatibility.Status.PASS);
            Path script=config.resolve("ipl._bp");time=Files.getLastModifiedTime(script);raw=Files.readAllBytes(script);raw[16]=0x56;
            Files.write(script,raw);Files.setLastModifiedTime(script,time);
            check(ProgramCompatibility.cachedSummary(config.toFile(),config.toFile(),"1.659","test").status==ProgramCompatibility.Status.RECHECK);
            result=ProgramCompatibility.scan(config.toFile(),config.toFile(),"1.659",new ProgramCompatibilityTest.Analyzer(),(d,n)->{});
            ProgramCompatibility.save(config.toFile(),config.toFile(),"1.659","test",result,"report");
            ProgramCompatibility.Analyzer evidenceAnalyzer=new ProgramCompatibilityTest.Analyzer(){
                public int[] analyze(byte[] data){return new int[]{1,2,0,0,0,0,0x50354556,2,1,1,1,0x8060,0,1,8,1};}
            };
            result=ProgramCompatibility.scan(config.toFile(),config.toFile(),"1.659",evidenceAnalyzer,(d,n)->{});
            ProgramCompatibility.save(config.toFile(),config.toFile(),"1.659","test",result,"report");
            Properties saved=new Properties();try(InputStream in=Files.newInputStream(config.resolve(".openbgi/compatibility.properties"))){saved.load(in);}
            check(saved.getProperty("evidence.retained").equals("1") && saved.getProperty("evidence.0.sha256").length()==64 && saved.getProperty("selectionSource").equals("manual"));
            Path table=config.resolve("games.json");Files.write(table,new byte[]{'a'});time=Files.getLastModifiedTime(table);
            String stamp;try(ResourceLayers layers=ResourceLayers.of(config.toFile(),config.toFile())){stamp=ResourceInventory.programDigest(layers);}
            Files.write(table,new byte[]{'b'});Files.setLastModifiedTime(table,time);
            try(ResourceLayers layers=ResourceLayers.of(config.toFile(),config.toFile())){check(!stamp.equals(ResourceInventory.programDigest(layers)));}
            Files.delete(table);
            result.cacheIdentity.complete=false;
            ProgramCompatibility.save(config.toFile(),config.toFile(),"1.659","test",result,"report");
            check(ProgramCompatibility.cachedSummary(config.toFile(),config.toFile(),"1.659","test").status==ProgramCompatibility.Status.PARTIAL);
            Path arcGame=Files.createDirectory(root.resolve("arc-index"));
            byte[] archive=EncodingProbeTest.archive(new String[]{"ipl._bp","extra._bp"},new byte[][]{ProgramCompatibilityTest.program(0x17),ProgramCompatibilityTest.program(0x17)},false);
            Path arc=arcGame.resolve("system.arc");Files.write(arc,archive);
            ProgramCompatibility.Result indexed=ProgramCompatibility.scan(arcGame.toFile(),arcGame.toFile(),"1.659",new ProgramCompatibilityTest.Analyzer(),(d,n)->{});
            ProgramCompatibility.save(arcGame.toFile(),arcGame.toFile(),"1.659","test",indexed,"report");
            time=Files.getLastModifiedTime(arc);archive[16]=(byte)'x';Files.write(arc,archive);Files.setLastModifiedTime(arc,time);
            check(ProgramCompatibility.cachedSummary(arcGame.toFile(),arcGame.toFile(),"1.659","test").status==ProgramCompatibility.Status.RECHECK);
            Path brokenGame=Files.createDirectory(root.resolve("broken-index"));
            archive=EncodingProbeTest.archive(new String[]{"ipl._bp","broken._bp"},new byte[][]{ProgramCompatibilityTest.program(0x17),ProgramCompatibilityTest.program(0x17)},false);
            EncodingProbeTest.put(archive,16+32+16,0x7fffffff);Files.write(brokenGame.resolve("system.arc"),archive);
            ProgramCompatibility.Result broken=ProgramCompatibility.scan(brokenGame.toFile(),brokenGame.toFile(),"1.659",new ProgramCompatibilityTest.Analyzer(),(d,n)->{});
            check(broken.checked==1 && broken.skipped==1 && broken.limited && broken.status()==ProgramCompatibility.Status.PARTIAL);
            Path snapshot=root.resolve("broken-snapshot");
            try(ResourceLayers layers=ResourceLayers.of(brokenGame.toFile(),brokenGame.toFile())){ProgramCompatibility.exportSnapshot(layers,snapshot.toFile());}
            String manifest=new String(Files.readAllBytes(snapshot.resolve("manifest.json")),java.nio.charset.StandardCharsets.UTF_8);
            check(manifest.contains("\"inventoryCount\":2") && manifest.contains("\"retained\":1") && manifest.contains("\"readFailures\":1") && manifest.contains("\"budgetLimited\":true"));
            GameSettings settings=GameSettings.load(config.toFile());settings.encoding="big5";settings.save(config.toFile());
            check(ProgramCompatibility.cachedSummary(config.toFile(),config.toFile(),"1.659","test").status==ProgramCompatibility.Status.RECHECK);
        }finally{try(java.util.stream.Stream<Path> paths=Files.walk(root)){paths.sorted(Comparator.reverseOrder()).forEach(path->{try{Files.delete(path);}catch(IOException bad){throw new UncheckedIOException(bad);}});}}
        System.out.println("Compatibility cache: "+checks+" checks passed");
    }
}
