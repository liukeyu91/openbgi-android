/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * ResourceInventory.java - directory metadata for compatibility and launch decisions.
 */
package org.openbgi.port;

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.*;

final class ResourceInventory {
    private static final int MAX_ENTRIES = 20000;
    private static final int MAX_DEPTH = 16;
    private final StringBuilder programs = new StringBuilder();
    private final boolean launch;
    private int entries;
    final List<String> resources = new ArrayList<>();

    private ResourceInventory(ResourceLayers layers, boolean launch) throws IOException {
        this.launch = launch;
        for (File dir : layers.directories()) visit(dir, "", 0);
    }

    static String programDigest(ResourceLayers layers) throws IOException {
        return new ResourceInventory(layers, false).programDigest();
    }

    // A launch also needs non-program resources, in the same layer and filename order.
    static ResourceInventory forLaunch(ResourceLayers layers) throws IOException {
        return new ResourceInventory(layers, true);
    }

    String programDigest() {
        return sha256(programs.toString().getBytes(StandardCharsets.UTF_8));
    }

    private void visit(File dir, String prefix, int depth) throws IOException {
        if (Thread.currentThread().isInterrupted()) throw new InterruptedIOException("启动准备已取消");
        if (depth > MAX_DEPTH || ++entries > MAX_ENTRIES) throw limitExceeded();
        File[] files = dir.listFiles();
        if (files == null) throw new IOException(launch ? "启动资源目录无法读取" : "Unreadable cache layer");
        Arrays.sort(files, Comparator.comparing(File::getName));
        for (File file : files) {
            // The cache budget only counts directories and program inputs. Launch counts every entry.
            if (launch && ++entries > MAX_ENTRIES) throw limitExceeded();
            if (Files.isSymbolicLink(file.toPath())) {
                if (launch) throw new IOException("启动资源不能使用符号链接");
                continue;
            }
            String name = file.getName().toLowerCase(Locale.ROOT);
            if (file.isDirectory()) {
                if (!name.startsWith(".") && !name.equals("userdata") && !name.equals("backup"))
                    visit(file, prefix + name + "/", depth + 1);
                continue;
            }

            boolean config = name.equals("games.json") || name.equals("translation.properties");
            boolean program = config || name.endsWith("._bp") || name.endsWith(".arc");
            if (!launch && !program) continue;
            String stamp = "|" + file.length() + "|" + file.lastModified();
            if (program) {
                if (!launch && ++entries > MAX_ENTRIES) throw limitExceeded();
                programs.append(file.getCanonicalPath()).append(stamp);
                if (config) programs.append('|').append(configDigest(file));
                programs.append('\n');
            }
            if (launch && file.isFile() && !isRuntimeOutput(name))
                resources.add(prefix + name + stamp);
        }
    }

    private static boolean isRuntimeOutput(String name) {
        return name.endsWith(".sav") || name.endsWith(".sud") || name.endsWith(".save") || name.equals("bgierror.txt");
    }

    private IOException limitExceeded() {
        return new IOException(launch ? "启动资源目录超出检查范围" : "Cache inventory limit");
    }

    static String configDigest(File file) throws IOException {
        if (!file.isFile()) return "absent";
        if (file.length() > 256 * 1024) throw new IOException("Cache config limit");
        return sha256(Files.readAllBytes(file.toPath()));
    }

    static String sha256(byte[] data) {
        try {
            byte[] digest = MessageDigest.getInstance("SHA-256").digest(data);
            StringBuilder text = new StringBuilder(64);
            for (byte b : digest) {
                text.append(Character.forDigit((b & 255) >>> 4, 16));
                text.append(Character.forDigit(b & 15, 16));
            }
            return text.toString();
        } catch (NoSuchAlgorithmException impossible) {
            throw new AssertionError(impossible);
        }
    }
}
