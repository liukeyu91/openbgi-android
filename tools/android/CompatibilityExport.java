/* SPDX-License-Identifier: GPL-2.0-only */
package org.openbgi.port;

import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/** A deliberately explicit allowlist: never serialize Result or its diagnostic objects. */
final class CompatibilityExport {
    private static final String CORE="openbgi-android/static";
    private static final int EVIDENCE_LIMIT=128, FINDING_LIMIT=64, IDENTITY_LIMIT=64, PROFILE_LIMIT=128;
    private CompatibilityExport() {}

    /** Finishes and flushes the ZIP, but leaves the caller's stream open. */
    static void write(OutputStream out,ProgramCompatibility.Result result,String build)throws IOException {
        if(out==null || result==null)throw new NullPointerException();
        String manifest="{\"schema\":1,\"core\":"+json(CORE)+
            ",\"sections\":[\"manifest.json\",\"compatibility.json\"],"+
            "\"redaction\":{\"mode\":\"allowlist\",\"paths\":\"omitted\",\"diagnostics\":\"omitted\","+
            "\"gameText\":\"omitted\",\"saveData\":\"omitted\",\"resourceBytes\":\"omitted\","+
            "\"scriptNames\":\"sha256-prefix-or-ordinal\",\"evidenceLimit\":128,\"findingLimit\":64}}\n";
        String report=report(result,build);
        // close releases the deflater even on failure; the shield never closes caller-owned out.
        try(ZipOutputStream zip=new ZipOutputStream(new OutputStream(){
            public void write(int value)throws IOException {out.write(value);}
            public void write(byte[] bytes,int offset,int length)throws IOException {out.write(bytes,offset,length);}
            public void flush()throws IOException {out.flush();}
            public void close()throws IOException {out.flush();}
        })){
            entry(zip,"manifest.json",manifest);
            entry(zip,"compatibility.json",report);
            zip.finish();zip.flush();
        }
    }
    private static void entry(ZipOutputStream zip,String name,String text)throws IOException {
        ZipEntry entry=new ZipEntry(name);entry.setTime(0L);
        zip.putNextEntry(entry);zip.write(text.getBytes(StandardCharsets.UTF_8));zip.closeEntry();
    }
    private static String report(ProgramCompatibility.Result r,String build){
        StringBuilder b=new StringBuilder("{\"schema\":1,\"core\":").append(json(CORE));
        string(b,"build",safeBuild(build));string(b,"profile",safeProfile(r.profile));
        b.append(",\"candidates\":");profiles(b,r.candidates);
        b.append(",\"preferred\":");profiles(b,r.preferred);
        string(b,"selectionSource",oneOf(r.selectionSource,"unresolved","manual","script-probe","game-match","compatible-base"));
        string(b,"outcome",r.outcome==null?"redacted":r.outcome.name());
        string(b,"status",r.status().name());
        b.append(",\"counts\":{");
        b.append("\"programs\":").append(r.programs);
        number(b,"checked",r.checked);number(b,"skipped",r.skipped);number(b,"problems",r.problems);
        number(b,"instructions",r.instructions);number(b,"samples",r.samples);
        number(b,"unreadableEntries",r.unreadableEntries);number(b,"failedAnalyses",r.failedAnalyses);
        number(b,"readFailures",r.readFailures);number(b,"budgetSkips",r.budgetSkips);
        number(b,"protocolErrors",r.protocolErrors);number(b,"evidenceTotal",r.evidenceTotal);
        number(b,"evidenceTruncated",r.evidenceTruncated);
        number(b,"evidenceAvailable",r.evidence.size());number(b,"evidenceExported",Math.min(EVIDENCE_LIMIT,r.evidence.size()));
        number(b,"evidenceOmitted",Math.max(0,r.evidence.size()-EVIDENCE_LIMIT));
        number(b,"findingsAvailable",r.findings.size());number(b,"findingsExported",Math.min(FINDING_LIMIT,r.findings.size()));
        number(b,"findingsOmitted",Math.max(0,r.findings.size()-FINDING_LIMIT));
        number(b,"candidatesAvailable",r.candidates.size());number(b,"preferredAvailable",r.preferred.size());
        number(b,"candidateReasonsAvailable",r.candidateReasons.size());
        number(b,"candidateReasonsOmitted",Math.max(0,r.candidateReasons.size()-PROFILE_LIMIT));
        b.append(",\"limited\":").append(r.limited).append('}');
        b.append(",\"findings\":[");int count=0;
        for(ProgramCompatibility.Finding f:r.findings.values()){
            if(count==FINDING_LIMIT)break;if(count++>0)b.append(',');
            b.append("{\"opcode\":").append(f.opcode);number(b,"kind",f.kind);number(b,"occurrences",f.occurrences);b.append('}');
        }
        b.append("],\"evidence\":[");count=0;
        for(ProgramCompatibility.Evidence e:r.evidence){
            if(count==EVIDENCE_LIMIT)break;if(count>0)b.append(',');
            String hash=safeHash(e.sha256);
            b.append("{\"sha256\":").append(json(hash));
            string(b,"logicalName",hash.isEmpty()?"script-"+count+"._bp":"script-"+hash.substring(0,16)+"._bp");
            string(b,"profile",safeProfile(e.profile));string(b,"candidate",safeProfile(e.candidate));
            string(b,"phase",oneOf(e.phase,"suggest","fullscan"));
            string(b,"capability",oneOf(e.capability,"conditional-display-mask","valid-direct-code-read","out-of-range-code-read"));
            number(b,"kind",e.kind);number(b,"opcode",e.opcode);number(b,"offset",e.offset);
            number(b,"value",Integer.toUnsignedLong(e.value));number(b,"aux",e.aux);
            number(b,"confidence",e.confidence);number(b,"operands",Integer.toUnsignedLong(e.operands));number(b,"width",e.width);
            b.append('}');count++;
        }
        b.append("],\"candidateReasons\":[");count=0;
        for(ProgramCompatibility.CandidateReason reason:r.candidateReasons){
            if(count==PROFILE_LIMIT)break;if(count++>0)b.append(',');
            b.append("{\"profile\":").append(json(safeProfile(reason.profile)));
            number(b,"structuralMatches",reason.structuralMatches);number(b,"modeMismatch",reason.modeMismatch);
            number(b,"validCodeReads",reason.validCodeReads);
            b.append(",\"preferred\":").append(reason.preferred).append(",\"candidate\":").append(reason.candidate).append('}');
        }
        b.append("],\"identity\":{\"complete\":").append(r.cacheIdentity.complete);
        number(b,"bytes",r.cacheIdentity.bytes);number(b,"available",r.cacheIdentity.slices.size());
        number(b,"omitted",Math.max(0,r.cacheIdentity.slices.size()-IDENTITY_LIMIT));
        b.append(",\"slices\":[");count=0;
        for(CompatibilityCache.Slice slice:r.cacheIdentity.slices.values()){
            if(count==IDENTITY_LIMIT)break;if(count++>0)b.append(',');
            b.append("{\"sha256\":").append(json(safeHash(slice.hash)));
            number(b,"offset",slice.offset);number(b,"size",slice.size);b.append('}');
        }
        return b.append("]}}\n").toString();
    }
    private static void profiles(StringBuilder b,List<String> profiles){
        b.append('[');int count=0;
        for(String profile:profiles){if(count==PROFILE_LIMIT)break;if(count++>0)b.append(',');b.append(json(safeProfile(profile)));}
        b.append(']');
    }
    private static String safeBuild(String value){
        return value!=null && value.length()<=128 && value.matches("[0-9][0-9A-Za-z._-]*")?value:"redacted";
    }
    private static String safeProfile(String value){
        if(value==null || value.length()>128 || !value.matches("[0-9A-Za-z._/-]+") || value.startsWith("/"))return "redacted";
        for(String part:value.split("/",-1))if(part.equals(".."))return "redacted";
        for(String profile:EngineProfiles.NAMES)if(value.equals(profile))return value;
        return "redacted";
    }
    private static String safeHash(String hash){return hash!=null && hash.matches("[0-9a-fA-F]{64}")?hash:"";}
    private static String oneOf(String value,String... allowed){
        for(String item:allowed)if(item.equals(value))return item;return "redacted";
    }
    private static void string(StringBuilder b,String key,String value){b.append(',').append(json(key)).append(':').append(json(value));}
    private static void number(StringBuilder b,String key,long value){b.append(',').append(json(key)).append(':').append(value);}
    /** Escape all controls and UTF-16 surrogates, including lone surrogate code units. */
    private static String json(String value){
        StringBuilder b=new StringBuilder("\"");
        for(int i=0;i<value.length();i++){
            char c=value.charAt(i);
            if(c=='"' || c=='\\')b.append('\\').append(c);
            else if(c<32 || Character.isSurrogate(c)){
                b.append("\\u");for(int shift=12;shift>=0;shift-=4)b.append("0123456789abcdef".charAt((c>>shift)&15));
            }else b.append(c);
        }
        return b.append('"').toString();
    }
}
