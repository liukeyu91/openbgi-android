/* SPDX-License-Identifier: GPL-2.0-only */
package org.openbgi.port;
import java.io.*;
import java.nio.file.*;
import java.util.*;

/** Synthetic fixtures only; no Android runtime or native library needed. */
public final class LaunchPlanTest {
    static int checks;
    static void check(boolean ok,String message){if(!ok)throw new AssertionError(message);checks++;}
    interface Attempt { void run()throws Exception; }
    static void reject(Attempt action,String message)throws Exception{
        try{action.run();throw new AssertionError("Accepted: "+message);}catch(IOException expected){check(expected.getMessage().contains(message),expected.toString());}
    }
    static final class Analyzer implements ProgramCompatibility.Analyzer {
        String current;int analyses,selects;boolean match,unique,fallback,tie;
        int[] display;
        public String select(String table,String profile,byte[] boot){
            selects++;current=profile;if(profile.equals("auto"))return match?"1.636":null;
            return fallback?"1.636":profile;
        }
        public int[] analyze(byte[] bytes){
            analyses++;
            if(display!=null && bytes[16]==0)return display;
            if(tie){
                if(current.equals("1.616"))return new int[]{1,2,0,1,1,0x81d0,0,1};
                return current.equals("1.636")?new int[]{1,2,0,0,0}:new int[]{0,0,0,0,0};
            }
            return unique&&!current.equals("1.636")?new int[]{0,0,0,0,0}:new int[]{1,2,0,0,0};
        }
    }
    static GameSettings settings(){GameSettings s=new GameSettings();s.chooseEncoding("sjis");return s;}
    static byte[] boot(){byte[] b=new byte[18];EncodingProbeTest.put(b,0,16);EncodingProbeTest.put(b,4,2);b[16]=0x17;b[17]=0x17;return b;}
    static void report(Path dir,String text)throws Exception{Files.createDirectories(dir.resolve(".openbgi"));Properties p=new Properties();p.load(new StringReader(text));Files.write(dir.resolve("translated-resource"),new byte[]{1,2,3});p.setProperty("resource.translated-resource",String.join("",Collections.nCopies(64,"a")));p.setProperty("packageIdentity",PatchImport.packageIdentity(Collections.singletonList(dir.toFile())));try(OutputStream out=Files.newOutputStream(dir.resolve(".openbgi/translation.properties"))){p.store(out,"synthetic");}}
    // PE with exactly one valid synthetic embedded EVB, not an executable program.
    static byte[] embeddedPatch(byte[] payload)throws IOException{
        ByteArrayOutputStream nodes=new ByteArrayOutputStream(),pe=new ByteArrayOutputStream();
        byte[] root=new byte[16];EncodingProbeTest.put(root,12,1);
        nodes.write(root);nodes.write("%DEFAULT FOLDER%".getBytes(java.nio.charset.StandardCharsets.UTF_16LE));nodes.write(new byte[]{0,0,3});nodes.write(new byte[25]);
        nodes.write(new byte[16]);nodes.write("intro".getBytes(java.nio.charset.StandardCharsets.UTF_16LE));nodes.write(new byte[]{0,0,2});
        byte[] meta=new byte[53];EncodingProbeTest.put(meta,2,payload.length);EncodingProbeTest.put(meta,49,payload.length);nodes.write(meta);
        byte[] dos=new byte[512];dos[0]='M';dos[1]='Z';EncodingProbeTest.put(dos,60,64);dos[64]='P';dos[65]='E';
        byte[] header=new byte[79];header[0]='E';header[1]='V';header[2]='B';EncodingProbeTest.put(header,64,79+nodes.size()+4-68);
        pe.write(dos);pe.write(header);nodes.writeTo(pe);pe.write(new byte[4]);pe.write(payload);return pe.toByteArray();
    }
    static void replaceIdentity(File reportRoot,String identity)throws Exception{
        File report=new File(reportRoot,".openbgi/translation.properties");Properties p=new Properties();
        try(InputStream in=new FileInputStream(report)){p.load(in);}
        if(identity==null)p.remove("packageIdentity");else p.setProperty("packageIdentity",identity);
        try(OutputStream out=new FileOutputStream(report)){p.store(out,"synthetic");}
    }
    static void prepareImported(File game,File source,Analyzer analyzer)throws Exception{
        try(ResourceLayers layers=ResourceLayers.of(game,source)){
            for(boolean core:new boolean[]{false,true})check(LaunchPlan.prepare(layers,settings(),core,analyzer)!=null,"imported package accepted by both cores");
        }
    }
    static void rejectStale(File game,File source,Analyzer analyzer)throws Exception{
        try(ResourceLayers layers=ResourceLayers.of(game,source)){
            reject(()->LaunchPlan.prepare(layers,settings(),false,analyzer),"导入报告缺失");
        }
    }
    static void embeddedBinding(Path root)throws Exception{
        Analyzer analyzer=new Analyzer();analyzer.match=true;
        byte[] patch=embeddedPatch(new byte[]{1,2,3}), changed=embeddedPatch(new byte[]{1,2,3,4});
        byte[] script=boot();
        List<GameImport.Archive> inputs=Arrays.asList(new GameImport.Archive("ipl._bp",script.length,()->new ByteArrayInputStream(script)),
            new GameImport.Archive("patch.exe",patch.length,()->new ByteArrayInputStream(patch)));
        File copied=root.resolve("copied-evb").toFile();
        GameImport.installFiles(copied,inputs,(a,b)->{},staging->{
            check(PatchImport.process(staging,new PatchImport.Profile[0],(a,b)->{}).resources==1,"copied PE extracted");
        });
        prepareImported(copied,copied,analyzer); // v2 survives publication rename
        Files.write(copied.toPath().resolve("patch.exe"),changed);rejectStale(copied,copied,analyzer);
        check(PatchImport.process(copied,new PatchImport.Profile[0],(a,b)->{}).repaired==1,"changed PE reimported");
        prepareImported(copied,copied,analyzer);
        Files.write(copied.toPath().resolve("another.exe"),patch);rejectStale(copied,copied,analyzer);
        Files.delete(copied.toPath().resolve("another.exe"));prepareImported(copied,copied,analyzer);
        Files.delete(copied.toPath().resolve("patch.exe"));rejectStale(copied,copied,analyzer);
        // Old reports created before the atomic .import-<id> rename remain valid.
        File legacy=root.resolve("copied-legacy").toFile();
        GameImport.installFiles(legacy,inputs,(a,b)->{},staging->{
            PatchImport.process(staging,new PatchImport.Profile[0],(a,b)->{});
            try{replaceIdentity(staging,PatchImport.legacyPackageIdentity(staging,staging));}catch(Exception error){throw new IOException(error);}
        });
        prepareImported(legacy,legacy,analyzer);
        replaceIdentity(legacy,null);rejectStale(legacy,legacy,analyzer); // unbound report must not suppress the PE scan
        File source=Files.createDirectory(root.resolve("linked-source")).toFile(),entry=root.resolve("linked-entry").toFile();
        Files.write(source.toPath().resolve("ipl._bp"),script);Files.write(source.toPath().resolve("patch.exe"),patch);
        DirectGame.register(entry,source,staging->PatchImport.process(source,DirectGame.data(staging,source),new PatchImport.Profile[0],(a,b)->{}));
        prepareImported(entry,source,analyzer);
        File data=DirectGame.privateLayer(entry);
        replaceIdentity(data,PatchImport.legacyPackageIdentity(source,source));prepareImported(entry,source,analyzer);
        Files.write(source.toPath().resolve("patch.exe"),changed);rejectStale(entry,source,analyzer);
        // A missing/invalid legacy identity without a recognized package is not a blocker for ordinary games.
        Path ordinary=Files.createDirectory(root.resolve("ordinary-legacy"));Files.write(ordinary.resolve("ipl._bp"),script);
        Files.write(ordinary.resolve("original.exe"),new byte[]{'M','Z',0,0});report(ordinary,"expanded=1\n");
        replaceIdentity(ordinary.toFile(),null);prepareImported(ordinary.toFile(),ordinary.toFile(),analyzer);
    }
    static void inventory(Path root) throws Exception {
        Path game = Files.createDirectory(root.resolve("inventory"));
        Path scripts = Files.createDirectory(game.resolve("Scripts"));
        Files.write(game.resolve("ipl._bp"), boot());
        Files.write(scripts.resolve("Opening._BP"), boot());
        Path image = Files.write(scripts.resolve("Title.png"), new byte[]{1});
        try (ResourceLayers layers = ResourceLayers.of(game.toFile(), game.toFile())) {
            String programs = ResourceInventory.programDigest(layers);
            ResourceInventory all = ResourceInventory.forLaunch(layers);
            check(programs.equals(all.programDigest()), "both scans agree on program inputs");
            check(all.resources.size() == 3 && all.resources.get(0).startsWith("scripts/opening._bp|"),
                "stable nested resource order");
            for (String dir : new String[]{"UserData", "BACKUP", ".hidden"})
                Files.write(Files.createDirectory(game.resolve(dir)).resolve("ignored.arc"), new byte[]{1});
            for (String file : new String[]{"slot.SAV", "slot.sud", "slot.save", "BGIError.txt"})
                Files.write(game.resolve(file), new byte[]{2});
            ResourceInventory withSaves = ResourceInventory.forLaunch(layers);
            check(programs.equals(withSaves.programDigest()) && all.resources.equals(withSaves.resources),
                "save and log writes do not invalidate a launch");
            Files.write(image, new byte[]{1, 2});
            ResourceInventory changed = ResourceInventory.forLaunch(layers);
            check(programs.equals(changed.programDigest()) && !all.resources.equals(changed.resources),
                "non-program changes only affect launch resources");
            Files.write(scripts.resolve("Second._bp"), boot());
            check(!programs.equals(ResourceInventory.programDigest(layers)), "new nested script invalidates cache");
        }
    }

    static void handoff(Path root) throws Exception {
        Path files = Files.createDirectory(root.resolve("app"));
        File game = Files.createDirectory(files.resolve("game")).toFile();
        Files.write(game.toPath().resolve("ipl._bp"), boot());
        GameSettings settings = settings();
        Analyzer analyzer = new Analyzer();
        analyzer.match = true;
        try (ResourceLayers layers = ResourceLayers.of(game, game)) {
            for (boolean upstream : new boolean[]{false, true}) {
                LaunchPlan plan = LaunchPlan.prepare(layers, settings, upstream, analyzer);
                LaunchPlanFile file = LaunchPlanFile.publish(files.toFile(), "game", plan);
                Properties saved = LaunchPlanFile.read(files.toFile(), file.token, "game");
                check(LaunchPlan.verify(layers, settings, upstream, analyzer, saved).identity.equals(plan.identity),
                    "published plan verifies in engine");
                check(saved.equals(LaunchPlanFile.read(files.toFile(), file.token, "game")), "recreation reuses token");
                reject(() -> LaunchPlanFile.read(files.toFile(), file.token, "other"), "无效");
                reject(() -> LaunchPlanFile.read(files.toFile(), "../" + file.token, "game"), "无效");
                Path path = files.resolve("launch-plans").resolve(file.token + ".properties");
                Files.write(path, "entryId=game\nbad=\\uZZZZ".getBytes("UTF-8"));
                reject(() -> LaunchPlanFile.read(files.toFile(), file.token, "game"), "无效");
                byte[] oversized = new byte[65536];
                byte[] header = "entryId=game\n#".getBytes("UTF-8");
                System.arraycopy(header, 0, oversized, 0, header.length);
                Files.write(path, oversized);
                reject(() -> LaunchPlanFile.read(files.toFile(), file.token, "game"), "无效");
                file.discard();
                check(!Files.exists(path), "cancelled plan removed");
                reject(() -> LaunchPlanFile.read(files.toFile(), file.token, "game"), "无效");
            }
        }
    }
    static void unlisted(Path root)throws Exception{
        Path game=Files.createDirectory(root.resolve("unlisted"));
        byte[] start=boot();start[4]=16;
        Files.write(game.resolve("ipl._bp"),start);
        Files.write(game.resolve("environ._bp"),boot());
        Files.write(game.resolve("config._bp"),ProgramCompatibilityTest.program(0x35));
        class Probe extends ProgramCompatibilityTest.Analyzer {
            String id="Other_42";
            public String bootProduct(byte[] boot){return id;}
            public int slotFit(byte[] bytes){return preference.equals("1.659.8")||preference.equals("1.680")?1:-1;}
            public String select(String table,String profile,byte[] bytes){
                preference=profile;
                return profile.equals("auto")?null:profile;
            }
            public int[] analyze(byte[] bytes){
                if(bytes[16]==0x35)return new int[]{1,2,2,0,0};
                if(bytes[4]==16 && preference.equals("1.636"))return new int[]{1,2,1,1,1,0x9109,0,2};
                return super.analyze(bytes);
            }
        }
        Probe probe=new Probe();
        try(ResourceLayers layers=ResourceLayers.of(game.toFile(),game.toFile())){
            GameSettings s=settings();
            for(boolean up:new boolean[]{false,true}){
                LaunchPlan plan=LaunchPlan.prepare(layers,s,up,probe);
                check(plan.profile.equals("1.659.8") && plan.product.equals("Other_42"),"slot evidence and product");
                check(LaunchPlan.verify(layers,s,up,probe,plan.properties()).product.equals("Other_42"),"same product");
                Properties changed=plan.properties();changed.setProperty("product","Injected");
                reject(()->LaunchPlan.verify(layers,s,up,probe,changed),"格式无效");
                probe.id="Another";
                reject(()->LaunchPlan.verify(layers,s,up,probe,plan.properties()),"不符");
                probe.id="Other_42";
            }
            probe.id="";
            reject(()->LaunchPlan.prepare(layers,s,false,probe),"手动选择");
        }
    }
    static void capabilities(Path root)throws Exception{
        Path game=Files.createDirectory(root.resolve("caps")),env=game.resolve("environ._bp");
        Files.write(game.resolve("ipl._bp"),boot());
        byte[] script=boot();script[16]=0;Files.write(env,script);
        Analyzer analyzer=new Analyzer();
        analyzer.display=new int[]{1,2,0,1,1,0x8060,0,4,0,ProgramCompatibility.EVIDENCE_MAGIC,2,1,1,1,0x8060,0,0x180,8,1};
        GameSettings s=settings();s.profile="1.659";
        try(ResourceLayers layers=ResourceLayers.of(game.toFile(),game.toFile())){
            LaunchPlan base=LaunchPlan.prepare(layers,s,false,analyzer);
            check(base.specifiedCaps==0 && base.displayMask==0 && analyzer.analyses==0,"default path unchanged");
            s.capabilities[0]=3;s.capabilities[1]=2;s.capabilities[2]=1;s.capabilities[3]=2;s.capabilities[4]=1;
            s.save(game.toFile());
            check(Arrays.equals(s.capabilities,GameSettings.load(game.toFile()).capabilities),"settings round trip");
            LaunchPlan plan=LaunchPlan.prepare(layers,s,false,analyzer);
            check(plan.profile.equals("1.659") && plan.specifiedCaps==30 && plan.enabledCaps==10 && plan.displayMask==0x180,"manual base plus selected axes");
            int count=analyzer.analyses;
            check(LaunchPlan.verify(layers,s,false,analyzer,plan.properties()).displayMask==0x180 && analyzer.analyses==count,"verify evidence without analysis");
            LaunchPlan other=LaunchPlan.prepare(layers,s,true,analyzer);
            check(other.specifiedCaps==0 && other.enabledCaps==0 && other.displayMask==0 && analyzer.analyses==count,"upstream isolation");
            Properties bad=plan.properties();bad.setProperty("enabledCaps","31");
            reject(()->LaunchPlan.verify(layers,s,false,analyzer,bad),"格式无效");
            s.capabilities[2]=2;
            reject(()->LaunchPlan.verify(layers,s,false,analyzer,plan.properties()),"不符");
            s.capabilities[2]=1;
            for(int index:new int[]{2,7,14,15,16,17}){
                int prev=analyzer.display[index];analyzer.display[index]=index==2?1:index==7?1:index==15?1:index==16?128:index==17?16:0x8061;
                check(LaunchPlan.prepare(layers,s,false,analyzer).displayMask==0,"ignore inconclusive evidence "+index);
                analyzer.display[index]=prev;
            }
            s.capabilities[0]=1;
            LaunchPlan off=LaunchPlan.prepare(layers,s,false,analyzer);
            check(off.displayMask==0 && off.specifiedCaps==31 && off.enabledCaps==10,"explicit display wins");
            s.capabilities[0]=3;
            java.nio.file.attribute.FileTime modified=Files.getLastModifiedTime(env);
            script[17]=0;Files.write(env,script);Files.setLastModifiedTime(env,modified);
            reject(()->LaunchPlan.verify(layers,s,false,analyzer,plan.properties()),"证据已变化");
            Arrays.fill(s.capabilities,0);s.save(game.toFile());
            check(Arrays.equals(s.capabilities,GameSettings.load(game.toFile()).capabilities),"reset");
        }
    }
    public static void main(String[] args)throws Exception{
        Path root=Files.createTempDirectory("openbgi-launch-plan-");
        try{
            Path game=Files.createDirectory(root.resolve("game"));Files.write(game.resolve("ipl._bp"),boot());
            GameSettings settings=settings();Analyzer analyzer=new Analyzer();
            try(ResourceLayers layers=ResourceLayers.of(game.toFile(),game.toFile())){
                reject(()->LaunchPlan.prepare(layers,settings,false,analyzer),"手动选择");
                analyzer.tie=true;
                for(boolean core:new boolean[]{false,true}){
                    LaunchPlan base=LaunchPlan.prepare(layers,settings,core,analyzer);
                    check(base.selectionSource.equals("compatible-base") && base.profile.equals("1.636"),"prefer implemented handlers");
                    check(LaunchPlan.verify(layers,settings,core,analyzer,base.properties()).profile.equals(base.profile),"same base after handoff");
                    check(settings.profile.equals("auto"),"session only");
                }
                analyzer.tie=false;
                settings.profile="1.616";LaunchPlan manual=LaunchPlan.prepare(layers,settings,false,analyzer);
                check(manual.profile.equals("1.616")&&manual.selectionSource.equals("manual"),"manual exact selection");
                analyzer.fallback=true;reject(()->LaunchPlan.prepare(layers,settings,false,analyzer),"手动引擎版本不可用");analyzer.fallback=false;
                settings.profile="force-unknown";reject(()->LaunchPlan.prepare(layers,settings,false,analyzer),"无效的手动");settings.profile="auto";
                analyzer.unique=true;LaunchPlan unique=LaunchPlan.prepare(layers,settings,false,analyzer);
                check(unique.profile.equals("1.636")&&unique.selectionSource.equals("script-probe"),"unique accepted");
                int scanned=analyzer.analyses,selected=analyzer.selects;
                check(LaunchPlan.verify(layers,settings,false,analyzer,unique.properties()).identity.equals(unique.identity),"verify identity");
                check(analyzer.analyses==scanned&&analyzer.selects==selected,"verify has no full scan/probe");
                analyzer.unique=false;analyzer.match=true;LaunchPlan matched=LaunchPlan.prepare(layers,settings,false,analyzer);
                check(matched.selectionSource.equals("game-match"),"known match accepted");
                check(analyzer.analyses==scanned,"known launch does not audit all scripts");
                scanned=analyzer.analyses;selected=analyzer.selects;
                LaunchPlan upstream=LaunchPlan.prepare(layers,settings,true,analyzer);
                check(upstream.profile.equals("1.636") && analyzer.analyses==scanned,"shared match, no extra probe");
                selected=analyzer.selects;
                settings.profile="1.616";analyzer.fallback=true;
                check(LaunchPlan.prepare(layers,settings,true,analyzer).profile.equals("1.616")&&analyzer.selects==selected,"upstream manual leaves native validation to host");
                settings.profile="auto";analyzer.fallback=false;
                check(!Files.exists(game.resolve(".openbgi")),"prepare and verify write no files");
                reject(()->LaunchPlan.verify(layers,settings,true,analyzer,matched.properties()),"不符");
                Properties altered=matched.properties();altered.setProperty("profile","1.616");reject(()->LaunchPlan.verify(layers,settings,false,analyzer,altered),"格式无效");
                byte[] changed=boot();changed[17]=0x18;long modified=game.resolve("ipl._bp").toFile().lastModified();Files.write(game.resolve("ipl._bp"),changed);game.resolve("ipl._bp").toFile().setLastModified(modified);
                reject(()->LaunchPlan.verify(layers,settings,false,analyzer,matched.properties()),"不符");Files.write(game.resolve("ipl._bp"),boot());
                settings.automaticEncoding=true;reject(()->LaunchPlan.prepare(layers,settings,false,analyzer),"编码尚未就绪");settings.chooseEncoding("sjis");
                settings.archiveLanguage="cn";reject(()->LaunchPlan.prepare(layers,settings,false,analyzer),"语言资源已缺失");settings.archiveLanguage="";
                Files.write(game.resolve("original.exe"),new byte[]{'M','Z',0,0});Files.write(game.resolve("movie.cpk"),new byte[]{0,1,2});
                LaunchPlan.prepare(layers,settings,false,analyzer);checks++;
                byte[] key={'C'^0x13,'P'^0x13,'K'^0x13,0x13};Files.write(game.resolve("movie.key"),key);
                reject(()->LaunchPlan.prepare(layers,settings,false,analyzer),"检测到尚未准备的汉化包");
                report(game,"profile=\nexpanded=1\npreserved=0\nrepaired=0\n");LaunchPlan ready=LaunchPlan.prepare(layers,settings,false,analyzer);check(ready!=null,"generic report accepted");
                Files.delete(game.resolve("translated-resource"));reject(()->LaunchPlan.prepare(layers,settings,false,analyzer),"已导入资源缺失");
                report(game,"expanded=1\n");
                Properties countOnly=new Properties();countOnly.setProperty("expanded","1");countOnly.setProperty("packageIdentity",PatchImport.packageIdentity(Collections.singletonList(game.toFile())));
                try(OutputStream out=Files.newOutputStream(game.resolve(".openbgi/translation.properties"))){countOnly.store(out,"synthetic invalid");}
                reject(()->LaunchPlan.prepare(layers,settings,false,analyzer),"导入报告缺失");
                report(game,"profile=\nexpanded=0\npreserved=1\nrepaired=0\n");reject(()->LaunchPlan.verify(layers,settings,false,analyzer,ready.properties()),"不符");
                LaunchPlan.prepare(layers,settings,false,analyzer);checks++;
                Files.write(game.resolve("movie.key"),new byte[]{0,0,0,0});reject(()->LaunchPlan.prepare(layers,settings,false,analyzer),"unsupported");
                Files.delete(game.resolve("movie.key"));Files.delete(game.resolve(".openbgi/translation.properties"));
                Files.write(game.resolve("patch.dll"),new byte[]{'E','V','B',0});reject(()->LaunchPlan.prepare(layers,settings,false,analyzer),"检测到尚未准备的汉化包");
                report(game,"resources=1\nprofile=\n");LaunchPlan expanded=LaunchPlan.prepare(layers,settings,false,analyzer);
                Files.write(game.resolve("intro"),new byte[]{1,2,3});reject(()->LaunchPlan.verify(layers,settings,false,analyzer,expanded.properties()),"不符");
                Files.delete(game.resolve("ipl._bp"));reject(()->LaunchPlan.prepare(layers,settings,true,analyzer),"启动脚本");
            }
            inventory(root);
            handoff(root);
            embeddedBinding(root);
            capabilities(root);
            unlisted(root);
            System.out.println("LaunchPlan: "+checks+" checks passed");
        }finally{try(java.util.stream.Stream<Path> paths=Files.walk(root)){paths.sorted(Comparator.reverseOrder()).forEach(p->{try{Files.delete(p);}catch(IOException bad){throw new UncheckedIOException(bad);}});}}
    }
}
