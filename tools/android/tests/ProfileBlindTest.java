// SPDX-License-Identifier: GPL-2.0-only
package org.openbgi.port;

import java.io.File;
import java.util.Locale;

/** Hold out the game-name lookup and check whether script evidence retains the known profile. */
public final class ProfileBlindTest {
    public static void main(String[] args) throws Exception {
        NativeProgramInspector nativeVm = new NativeProgramInspector();
        ProgramCompatibility.Analyzer blind = new ProgramCompatibility.Analyzer() {
            public String select(String path, String profile, byte[] boot) {
                return profile.equals("auto") ? null : nativeVm.select(path, profile, boot);
            }
            public int[] analyze(byte[] data) { return nativeVm.analyze(data); }
        };
        int failures = 0;
        for (String path : args) {
            File game = new File(path);
            if (!game.isDirectory()) throw new IllegalArgumentException(path);
            ProgramCompatibility.Result known = ProgramCompatibility.scan(game, game, "auto", nativeVm, (i,n)->{});
            ProgramCompatibility.Result trial = ProgramCompatibility.scan(game, game, "auto", blind, (i,n)->{});
            boolean reference = !known.profile.isEmpty() && known.candidates.isEmpty();
            boolean retained = reference && trial.candidates.contains(known.profile) &&
                (trial.preferred.isEmpty() || trial.preferred.contains(known.profile));
            String verdict = !reference ? "NO_REFERENCE" : !retained ? "MISS" :
                trial.candidates.size()==1 ? "UNIQUE" : "TIED";
            System.out.printf(Locale.ROOT,"%s %s reference=%s samples=%d preferred=%s candidates=%s outcome=%s failed=%d readFailures=%d budget=%d protocol=%d evidence=%d/%d%n",
                game.getName(),verdict,reference ? known.profile : "-",trial.samples,trial.preferred,trial.candidates,
                trial.outcome,trial.failedAnalyses,trial.readFailures,trial.budgetSkips,trial.protocolErrors,trial.evidence.size(),trial.evidenceTotal);
            if (!retained) failures++;
        }
        if (failures>0) throw new AssertionError(failures+" missing or unmatched references");
    }
}
