/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * LaunchPlanFile.java - atomic handoff from the library to the engine process.
 */
package org.openbgi.port;

import java.io.*;
import java.nio.file.*;
import java.util.Properties;
import java.util.UUID;

final class LaunchPlanFile {
    private static final int SIZE_LIMIT = 64 * 1024;
    final String token;
    private final Path path;

    private LaunchPlanFile(File files, String token) {
        this.token = token;
        path = files.toPath().resolve("launch-plans").resolve(token + ".properties");
    }

    static LaunchPlanFile publish(File files, String entryId, LaunchPlan plan) throws IOException {
        LaunchPlanFile file = new LaunchPlanFile(files, UUID.randomUUID().toString());
        Properties saved = plan.properties();
        saved.setProperty("entryId", entryId);

        Path directory = Files.createDirectories(file.path.getParent());
        if (Files.isSymbolicLink(directory)) throw invalidPlan();
        Path temp = Files.createTempFile(directory, file.token, ".tmp");
        try {
            try (OutputStream out = Files.newOutputStream(temp)) {
                saved.store(out, "OpenBGI one-session launch plan");
            }
            Files.move(temp, file.path, StandardCopyOption.ATOMIC_MOVE);
            return file;
        } finally {
            Files.deleteIfExists(temp);
        }
    }

    // Only discard a cancelled launch. Activity recreation reuses the original token.
    void discard() {
        path.toFile().delete();
    }

    static Properties read(File files, String token, String entryId) throws IOException {
        if (token == null || !token.matches("[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}") ||
                !GameSettings.validEntryId(entryId)) throw invalidPlan();

        Path path = new LaunchPlanFile(files, token).path;
        if (Files.isSymbolicLink(path.getParent()) ||
                !Files.isRegularFile(path, LinkOption.NOFOLLOW_LINKS)) throw invalidPlan();

        byte[] bytes = new byte[SIZE_LIMIT];
        int size = 0;
        try (InputStream in = Files.newInputStream(path, LinkOption.NOFOLLOW_LINKS)) {
            int n;
            while (size < bytes.length && (n = in.read(bytes, size, bytes.length - size)) != -1)
                size += n;
        } catch (IOException error) {
            throw new IOException("无法读取启动计划，请返回游戏库重新启动", error);
        }
        if (size == SIZE_LIMIT) throw invalidPlan();

        Properties saved = new Properties();
        try {
            saved.load(new ByteArrayInputStream(bytes, 0, size));
        } catch (IllegalArgumentException malformed) {
            throw invalidPlan();
        }
        if (!entryId.equals(saved.getProperty("entryId"))) throw invalidPlan();
        return saved;
    }

    private static IOException invalidPlan() {
        return new IOException("启动计划缺失或无效，请返回游戏库重新启动");
    }
}
