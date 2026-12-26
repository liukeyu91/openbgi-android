/* SPDX-License-Identifier: GPL-2.0-only */
package org.openbgi.port;

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.security.*;
import java.util.*;

/** Immutable, read-only launch decision. Callers own persistence and ResourceLayers. */
final class LaunchPlan {
    static final String SCHEMA="openbgi-launch-plan-v2";
    private static final String PATCH_MESSAGE="检测到尚未准备的汉化包，请先处理汉化补丁；若要运行原版，请选择独立的原版资源目录";
    final String core,profile,selectionSource,encoding,archiveLanguage,bootSha256,identity;

    final int specifiedCaps,enabledCaps,displayMask;
    private final ProgramCompatibility.DisplayHint hint;
    private LaunchPlan(String core,String profile,String source,String encoding,String language,String boot,String identity,
                       int specified,int enabled,ProgramCompatibility.DisplayHint hint){
        this.core=core;this.profile=profile;selectionSource=source;this.encoding=encoding;
        archiveLanguage=language;bootSha256=boot;this.identity=identity;
        specifiedCaps=specified;enabledCaps=enabled;this.hint=hint;displayMask=hint==null?0:hint.mask;
    }
    private static boolean automatic(String source){
        return "game-match".equals(source) || "script-probe".equals(source) || "compatible-base".equals(source);
    }
    static LaunchPlan prepare(ResourceLayers layers,GameSettings settings,boolean upstream,ProgramCompatibility.Analyzer analyzer)throws IOException{
        Snapshot before=snapshot(layers,settings,upstream);
        String profile,source;
        if(!"auto".equals(settings.profile)){
            profile=manual(layers,settings.profile,upstream,analyzer);source="manual";
        }else{
            ProgramCompatibility.Result result=ProgramCompatibility.resolveForLaunch(layers,settings.profile,analyzer);
            if(result.profile==null || result.profile.isEmpty() ||
                !automatic(result.selectionSource))
                throw new IOException("引擎证据不足或候选冲突/并列，请手动选择引擎版本（"+result.outcome+"）");
            profile=result.profile;source=result.selectionSource;
            if(profile.equals("auto") || !Arrays.asList(EngineProfiles.NAMES).contains(profile))
                throw new IOException("引擎证据不足，请手动选择有效的引擎版本");
        }
        ProgramCompatibility.DisplayHint hint=!upstream && settings.capabilities[0]==3
            ?ProgramCompatibility.displayHint(layers,settings,analyzer,null):null;
        Snapshot after=snapshot(layers,settings,upstream);
        if(!before.identity.equals(after.identity))throw new IOException("准备期间资源已变化，请重新准备启动");
        return after.plan(upstream,profile,source,hint);
    }
    private static String manual(ResourceLayers layers,String requested,boolean upstream,ProgramCompatibility.Analyzer analyzer)throws IOException{
        if(requested==null || requested.equals("auto") || !Arrays.asList(EngineProfiles.NAMES).contains(requested))
            throw new IOException("无效的手动引擎版本，请重新选择");
        // Upstream validates its built-in profile in the native host; Android's table is not its authority.
        if(upstream)return requested;
        File config=ProgramCompatibility.table(layers.game,layers.base);
        String selected=analyzer.select(config.isFile()?config.toString():"",requested,null);
        if(!requested.equals(selected))throw new IOException("手动引擎版本不可用，请重新选择");
        return selected;
    }
    Properties properties(){
        Properties p=new Properties();p.setProperty("schema",SCHEMA);p.setProperty("core",core);
        p.setProperty("profile",profile);p.setProperty("selectionSource",selectionSource);
        p.setProperty("encoding",encoding);p.setProperty("archiveLanguage",archiveLanguage);
        p.setProperty("bootSha256",bootSha256);p.setProperty("identity",identity);
        p.setProperty("specifiedCaps",Integer.toString(specifiedCaps));
        p.setProperty("enabledCaps",Integer.toString(enabledCaps));
        p.setProperty("displayMask",Integer.toString(displayMask));
        p.setProperty("displaySha256",hint==null?"":hint.sha256);
        p.setProperty("displayOffset",hint==null?"":Integer.toString(hint.offset));
        p.setProperty("decisionSha256",decision(p));return p;
    }
    /** Recheck resources without probing/analyzing programs again. Properties are local state, not a signature. */
    static LaunchPlan verify(ResourceLayers layers,GameSettings settings,boolean upstream,ProgramCompatibility.Analyzer analyzer,Properties saved)throws IOException{
        if(saved==null || !SCHEMA.equals(saved.getProperty("schema")) || !decision(saved).equals(saved.getProperty("decisionSha256")))
            throw new IOException("启动计划格式无效或已变化，请重新准备启动");
        String profile=saved.getProperty("profile",""),source=saved.getProperty("selectionSource","");
        if(!"auto".equals(settings.profile)){
            if(!manual(layers,settings.profile,upstream,analyzer).equals(profile) || !source.equals("manual"))throw stale();
        }else if(profile.equals("auto") || !Arrays.asList(EngineProfiles.NAMES).contains(profile) ||
            !automatic(source))throw stale();
        ProgramCompatibility.DisplayHint hint=null;
        if(!"0".equals(saved.getProperty("displayMask"))){
            if(upstream || settings.capabilities[0]!=3)throw stale();
            try{
                int mask=Integer.parseInt(saved.getProperty("displayMask")),offset=Integer.parseInt(saved.getProperty("displayOffset"));
                if(mask<256 || mask>65535 || offset<0)throw stale();
                hint=new ProgramCompatibility.DisplayHint(saved.getProperty("displaySha256"),offset,mask);
            }catch(NumberFormatException bad){throw stale();}
            ProgramCompatibility.displayHint(layers,settings,null,hint);
        }
        LaunchPlan current=snapshot(layers,settings,upstream).plan(upstream,profile,source,hint);
        Properties expected=current.properties();
        for(String key:expected.stringPropertyNames())if(!expected.getProperty(key).equals(saved.getProperty(key)))throw stale();
        return current;
    }
    private static IOException stale(){return new IOException("启动计划与当前资源或设置不符，请重新准备启动");}
    private static String decision(Properties p){
        StringBuilder text=new StringBuilder();
        for(String key:new String[]{"schema","core","profile","selectionSource","encoding","archiveLanguage","bootSha256","identity",
            "specifiedCaps","enabledCaps","displayMask","displaySha256","displayOffset"})
            field(text,key,p.getProperty(key,""));
        return hash(text.toString().getBytes(StandardCharsets.UTF_8));
    }
    private static final class Snapshot {
        String encoding,language,boot,identity;
        int specified,enabled;
        LaunchPlan plan(boolean upstream,String profile,String source,ProgramCompatibility.DisplayHint hint){
            return new LaunchPlan(upstream?"openbgi-upstream-1.1":"openbgi-android/static",profile,source,encoding,language,boot,identity,specified,enabled,hint);
        }
    }
    private static Snapshot snapshot(ResourceLayers layers,GameSettings s,boolean upstream)throws IOException{
        if(!s.encodingReady() || !Arrays.asList("sjis","gbk","utf8","big5").contains(s.encoding))
            throw new IOException("文本编码尚未就绪，请先检测或手动选择编码");
        byte[] boot=ProgramCompatibility.bootProgram(layers,s);
        if(boot==null || boot.length<16)throw new IOException("找不到可读取的启动脚本，请检查游戏资源");
        Snapshot result=new Snapshot();result.encoding=s.encoding;
        ArchiveLanguage language=layers.resolve(s.archiveLanguage);result.language=language==null?"":language.id;result.boot=hash(boot);
        if(!s.archiveLanguage.isEmpty() && !s.archiveLanguage.equals(result.language))
            throw new IOException("选定的语言资源已缺失，请重新选择；不会自动切回原版或其他语言");
        StringBuilder text=new StringBuilder();
        field(text,"schema",SCHEMA);field(text,"core",upstream?"openbgi-upstream-1.1":"openbgi-android/static");
        field(text,"inventory",CompatibilityCache.inventory(layers));
        field(text,"config",CompatibilityCache.config(ProgramCompatibility.table(layers.game,layers.base)));
        field(text,"boot",result.boot);field(text,"encoding",s.encoding);field(text,"profile",s.profile);
        if(!upstream)for(int i=0;i<s.capabilities.length;i++){
            int choice=s.capabilities[i];
            field(text,GameSettings.AXES[i],Integer.toString(choice));
            if(choice==1 || choice==2)result.specified|=1<<i;
            if(choice==2)result.enabled|=1<<i;
        }
        field(text,"archiveLanguage",s.archiveLanguage);field(text,"resolvedLanguage",result.language);
        field(text,"encodingMode",Boolean.toString(s.automaticEncoding));field(text,"encodingDetection",s.encodingDetection);
        field(text,"encodingVersion",Integer.toString(s.encodingDetectorVersion));
        field(text,"translationProfile",s.translationProfile);field(text,"fontFamily",s.fontFamily);
        if(layers.disc!=null){
            File source=ContainerGame.requireSource(layers.game);
            ContainerGame.SourceStamp stamp=layers.disc.requireUnchanged(source);
            field(text,"container",stamp.path+"|"+stamp.modified+"|"+stamp.bytes+"|"+stamp.fileKey);
        }
        int[] entries={0};for(File dir:layers.directories())resourceMetadata(dir,"",0,entries,text);
        patchState(layers,text);result.identity=hash(text.toString().getBytes(StandardCharsets.UTF_8));return result;
    }
    private static void resourceMetadata(File dir,String prefix,int depth,int[] count,StringBuilder text)throws IOException{
        if(Thread.currentThread().isInterrupted())throw new InterruptedIOException("启动准备已取消");
        if(depth>16 || ++count[0]>20000)throw new IOException("启动资源目录超出检查范围");
        File[] files=dir.listFiles();if(files==null)throw new IOException("启动资源目录无法读取");
        Arrays.sort(files,Comparator.comparing(File::getName));
        for(File file:files){
            if(++count[0]>20000)throw new IOException("启动资源目录超出检查范围");
            String name=file.getName().toLowerCase(Locale.ROOT),relative=prefix+name;
            if(Files.isSymbolicLink(file.toPath()))throw new IOException("启动资源不能使用符号链接");
            if(file.isDirectory()){
                if(!name.startsWith(".") && !name.equals("userdata") && !name.equals("backup"))resourceMetadata(file,relative+"/",depth+1,count,text);
            }else if(file.isFile() && !name.endsWith(".sav") && !name.endsWith(".sud") && !name.endsWith(".save") && !name.equals("bgierror.txt"))
                field(text,"resource",relative+"|"+file.length()+"|"+file.lastModified());
        }
    }
    private static void field(StringBuilder text,String key,String value){text.append(key).append(':').append(value.length()).append(':').append(value).append('\n');}
    private static String hash(byte[] data){
        try{byte[] digest=MessageDigest.getInstance("SHA-256").digest(data);StringBuilder out=new StringBuilder(64);
            for(byte b:digest)out.append(String.format(Locale.ROOT,"%02x",b&255));return out.toString();
        }catch(NoSuchAlgorithmException impossible){throw new AssertionError(impossible);}
    }
    private static byte[] header(File file)throws IOException{
        try(InputStream in=new FileInputStream(file)){byte[] bytes=new byte[16];int n,at=0;
            while(at<bytes.length && (n=in.read(bytes,at,bytes.length-at))!=-1)at+=n;
            return Arrays.copyOf(bytes,at);}
    }
    private static long count(Properties p,String key)throws IOException{
        try{long n=Long.parseLong(p.getProperty(key,"0"));if(n<0 || n>1000000)throw new NumberFormatException();return n;}
        catch(NumberFormatException bad){throw new IOException("汉化导入报告计数无效",bad);}
    }
    private static boolean importedResourcesVisible(Properties report,ResourceLayers layers)throws IOException{
        int recorded=0;Map<String,File> resources=new HashMap<>();
        for(File directory:layers.directories()){
            File[] files=directory.listFiles();if(files==null || files.length>20000)throw new IOException("汉化资源层无法读取或过大");
            for(File file:files)resources.put(file.getName().toLowerCase(Locale.ROOT),file);
        }
        for(String key:report.stringPropertyNames())if(key.startsWith("resource.")){
            if(++recorded>20000)throw new IOException("汉化资源记录超出检查范围");
            String name=key.substring(9),expected=report.getProperty(key,"");
            PatchEvb.safeName(name);
            if(!expected.matches("[0-9a-f]{64}"))throw new IOException("汉化资源身份记录无效");
            File visible=resources.get(name.toLowerCase(Locale.ROOT));
            if(visible==null || !visible.isFile() || Files.isSymbolicLink(visible.toPath()))
                throw new IOException(PATCH_MESSAGE+"（已导入资源缺失："+name+"）");
        }
        return recorded>0;
    }
    /** Recognize known envelopes and bind the completed import to visible managed resources. */
    private static void patchState(ResourceLayers layers,StringBuilder identity)throws IOException{
        boolean prepared=false,known=false,unsupported=false;int count=0;
        Set<String> importedPackageIdentities=new HashSet<>();
        for(File dir:layers.directories()){
            File report=new File(dir,".openbgi/translation.properties");
            if(report.exists()){
                if(!report.isFile() || Files.isSymbolicLink(report.toPath()) || report.length()>4*1024*1024)throw new IOException("汉化导入报告无法读取或过大");
                byte[] bytes;
                try(InputStream in=new FileInputStream(report)){ByteArrayOutputStream out=new ByteArrayOutputStream();byte[] b=new byte[8192];int n;
                    while((n=in.read(b))!=-1){if(out.size()+n>4*1024*1024)throw new IOException("汉化导入报告过大");out.write(b,0,n);}bytes=out.toByteArray();}
                Properties p=new Properties();try{p.load(new ByteArrayInputStream(bytes));}catch(IllegalArgumentException bad){throw new IOException("汉化导入报告格式无效",bad);}
                boolean imported=count(p,"expanded")+count(p,"preserved")+count(p,"repaired")+count(p,"resources")>0
                    && importedResourcesVisible(p,layers);
                prepared|=imported;
                String importedIdentity=p.getProperty("packageIdentity","");
                if(imported&&PatchImport.validPackageIdentity(importedIdentity))importedPackageIdentities.add(importedIdentity);
                field(identity,"report",hash(bytes));
            }else field(identity,"report","absent");
            File[] files=dir.listFiles();if(files==null || files.length>20000)throw new IOException("汉化包目录无法读取或超出检查范围");
            Arrays.sort(files,Comparator.comparing(File::getName));Map<String,File> names=new HashMap<>();
            for(File file:files){String name=file.getName().toLowerCase(Locale.ROOT);if(names.put(name,file)!=null)throw new IOException("目录存在大小写重名项");}
            for(File file:files){
                if(Thread.currentThread().isInterrupted())throw new InterruptedIOException("启动准备已取消");
                String name=file.getName().toLowerCase(Locale.ROOT);
                if(!file.isFile())continue;
                if(++count>20000 || Files.isSymbolicLink(file.toPath()))throw new IOException("汉化包元数据无法读取或超出检查范围");
                byte[] head=header(file);
                if(!(name.endsWith(".exe") || name.endsWith(".dll") || name.endsWith(".cpk") || name.endsWith(".key")) && !PatchEvb.magic(head))continue;
                // Package bytes are deliberately not swept; only metadata and 16-byte headers are bound.
                field(identity,"package",name+"|"+file.length()+"|"+file.lastModified()+"|"+hash(head));
                if(PatchEvb.magic(head))known=true;
                // An EXE may contain a real embedded bundle rather than an EVB header.
                // The existing bounded PE scanner validates candidates; it never loads code.
                if(name.endsWith(".exe") && importedPackageIdentities.isEmpty()){
                    try(PatchEvb embedded=PatchEvb.embedded(file)){if(embedded!=null)known=true;}
                }
                if(name.endsWith(".cpk")){
                    File key=names.get(name.substring(0,name.length()-4)+".key");
                    if(key!=null){if(!key.isFile() || Files.isSymbolicLink(key.toPath()))throw new IOException(PATCH_MESSAGE+"（配套密钥不可读取）");
                        if(PatchCpk.supportedKeyHeader(header(key)))known=true;else unsupported=true;}
                }
            }
        }
        if(unsupported)throw new IOException(PATCH_MESSAGE+"（不支持的配套密钥格式 unsupported key）");
        // A previously bound EXE-only import must still match even when its PE scanner
        // was skipped, or the carrier was removed. Unbound legacy reports get the normal scan.
        if((known || !importedPackageIdentities.isEmpty()) && (!prepared || !PatchImport.packageIdentityMatches(layers.base,importedPackageIdentities)))
            throw new IOException(PATCH_MESSAGE+"（导入报告缺失或资源包已变化，请重新处理）");
    }
}
