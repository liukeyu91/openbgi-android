/* SPDX-License-Identifier: GPL-2.0-only */
package org.openbgi.port;

import java.io.File;

/** Offline snapshot launcher. Output contains private game bytes; do not publish it. */
public final class ProfileSnapshot {
    public static void main(String[] args)throws Exception {
        if(args.length!=2){
            System.err.println("usage: ProfileSnapshot GAME_DIR OUTPUT_DIR");
            System.exit(2);
        }
        File game=new File(args[0]);
        try(ResourceLayers layers=ResourceLayers.of(game,game)){
            ProgramCompatibility.exportSnapshot(layers,new File(args[1]));
        }
        System.err.println("Snapshot contains private decoded game resources: use temporarily and do not publish.");
        System.err.println("games.json was not copied (it may contain personal paths); configSha256 identifies it when available.");
        System.err.println("For C replay, provide the original configuration separately with --games ORIGINAL_PATH.");
    }
}
