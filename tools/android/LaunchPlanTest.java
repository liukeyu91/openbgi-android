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
        String current;int analyses,selects;boolean match,unique,fallback;
        public String select(String table,String profile,byte[] boot){
            selects++;current=profile;if(profile.equals("auto"))return match?"1.636":null;
            return fallback?"1.636":profile;
        }
        public int[] analyze(byte[] bytes){analyses++;return unique&&!current.equals("1.636")?new int[]{0,0,0,0,0}:new int[]{1,2,0,0,0};}
    }
    static GameSettings settings(){GameSettings s=new GameSettings();s.chooseEncoding("sjis");return s;}
    static byte[] boot(){byte[] b=new byte[18];EncodingProbeTest.put(b,0,16);EncodingProbeTest.put(b,4,2);b[16]=0x17;b[17]=0x17;return b;}
    static void report(Path dir,String text)throws Exception{Files.createDirectories(dir.resolve(".openbgi"));Properties p=new Properties();p.load(new StringReader(text));Files.write(dir.resolve("translated-resource"),new byte[]{1,2,3});p.setProperty("resource.translated-resource",String.join("",Collections.nCopies(64,"a")));p.setProperty("packageIdentity",PatchImport.packageIdentity(Collections.singletonList(dir.toFile())));try(OutputStream out=Files.newOutputStream(dir.resolve(".openbgi/translation.properties"))){p.store(out,"synthetic");}}
    public static void main(String[] args)throws Exception{
        Path root=Files.createTempDirectory("openbgi-launch-plan-");
        try{
            Path game=Files.createDirectory(root.resolve("game"));Files.write(game.resolve("ipl._bp"),boot());
            GameSettings settings=settings();Analyzer analyzer=new Analyzer();
            try(ResourceLayers layers=ResourceLayers.of(game.toFile(),game.toFile())){
                reject(()->LaunchPlan.prepare(layers,settings,false,analyzer),"手动选择");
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
                reject(()->LaunchPlan.prepare(layers,settings,true,analyzer),"明确选择手动档案");
                check(analyzer.analyses==scanned&&analyzer.selects==selected,"upstream does not borrow analyzer");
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
            System.out.println("LaunchPlan: "+checks+" checks passed");
        }finally{try(java.util.stream.Stream<Path> paths=Files.walk(root)){paths.sorted(Comparator.reverseOrder()).forEach(p->{try{Files.delete(p);}catch(IOException bad){throw new UncheckedIOException(bad);}});}}
    }
}
