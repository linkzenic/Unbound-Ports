package com.dishii.soh;

import java.io.*;
import java.net.URL;
import java.util.concurrent.atomic.AtomicBoolean;
import javax.net.ssl.HttpsURLConnection;
import org.apache.commons.compress.archivers.sevenz.SevenZFile;
import org.apache.commons.compress.archivers.sevenz.SevenZArchiveEntry;

final class OotReloaded {
    static final long SIZE = 626160013L;
    private static final String URL_HD = "https://github.com/GhostlyDark/OoT-Reloaded/releases/download/v11.0.0/oot-reloaded-v11.0.0-soh-o2r-hd.7z";
    private static final String SHA = "a6a551e880739de7f5313888f6cf4eea2eb9d2f04274697fe8ad524ea3c30161";
    private static final String DIR = ".downloaded-mods/oot-reloaded/";
    private static final String PACK = DIR + "OoT-Reloaded-v11-HD.o2r";

    private static final long UNPACKED = 4062463848L;
    private static final long RESERVE = 64L * 1024 * 1024;

    private static final String PACK_SHA = "988f0e49c3e46a169c21c9c510a7ebf9b5d17a3ba660ca06721f6e2a2804ee07";

    // The importer only renames verified files into this private slot. Avoid hashing 4 GB on the UI thread.
    static boolean present(File root) {
        try { return MissingLinkHd.inside(root, PACK).length() == UNPACKED; }
        catch (IOException e) { return false; }
    }

    static String installed(File root) {
        try {
            File pack = MissingLinkHd.inside(root, PACK);
            return pack.length() == UNPACKED && PACK_SHA.equals(BundledMlAssets.hash(pack)) ? pack.getAbsolutePath() : "";
        } catch (IOException e) { return ""; }
    }

    private static void download(File file, AtomicBoolean cancel, MissingLinkHd.Progress progress) throws IOException {
        URL url = new URL(URL_HD);
        for (int redirects = 0; redirects <= 4; redirects++) {
            MissingLinkHd.check(cancel);
            if (!"https".equals(url.getProtocol()) || url.getPort() != -1 ||
                !("github.com".equals(url.getHost()) || "release-assets.githubusercontent.com".equals(url.getHost())))
                throw new IOException("Unexpected release host");
            HttpsURLConnection conn = (HttpsURLConnection) url.openConnection();
            try {
                conn.setInstanceFollowRedirects(false);
                conn.setConnectTimeout(15000);
                conn.setReadTimeout(30000);
                conn.setRequestProperty("Accept-Encoding", "identity");
                int code = conn.getResponseCode();
                if (code == 302 || code == 301 || code == 307 || code == 308) {
                    String next = conn.getHeaderField("Location");
                    if (next == null) throw new IOException("Missing download link");
                    url = new URL(url, next);
                    continue;
                }
                if (code != 200) throw new IOException("GitHub returned HTTP " + code);
                try (InputStream in = conn.getInputStream(); FileOutputStream out = new FileOutputStream(file)) {
                    copy(in, out, SIZE, "Downloading OoT Reloaded", cancel, progress);
                }
                return;
            } finally {
                conn.disconnect();
            }
        }
        throw new IOException("Too many download redirects");
    }

    private static void copy(InputStream in, FileOutputStream out, long size, String stage,
                             AtomicBoolean cancel, MissingLinkHd.Progress progress) throws IOException {
        byte[] buffer = new byte[131072];
        long total = 0, last = 0;
        int n;
        while ((n = in.read(buffer)) != -1) {
            MissingLinkHd.check(cancel);
            total += n;
            if (total > size) throw new IOException("Unexpected file size");
            out.write(buffer, 0, n);
            long now = System.nanoTime();
            if (now - last > 200000000) {
                progress.update(stage, 0, 0, total, size);
                last = now;
            }
        }
        if (total != size) throw new IOException("Incomplete texture pack");
        out.getFD().sync();
    }

    static void install(File root, AtomicBoolean cancel, MissingLinkHd.Progress progress) throws IOException {
        File pack = MissingLinkHd.inside(root, PACK);
        File archive = MissingLinkHd.inside(root, DIR + "hd.7z");
        File temp = MissingLinkHd.inside(root, PACK + ".part");
        File dir = pack.getParentFile();
        if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("Cannot create texture folder");
        if (dir.getUsableSpace() < SIZE + UNPACKED + RESERVE) throw new IOException("Free more storage and retry");
        if (temp.exists() && !temp.delete()) throw new IOException("Cannot clear partial download");
        try {
            download(archive, cancel, progress);
            progress.update("Verifying download", 0, 0, 0, 0);
            if (!SHA.equals(BundledMlAssets.hash(archive))) throw new IOException("Download checksum mismatch");
            MissingLinkHd.check(cancel);
            try (SevenZFile seven = SevenZFile.builder().setFile(archive).get()) {
                for (SevenZArchiveEntry entry : seven.getEntries()) {
                    if (!entry.getName().endsWith(".o2r")) continue;
                    if (entry.getSize() != UNPACKED || entry.getSize() > dir.getUsableSpace() - RESERVE)
                        throw new IOException("Insufficient space for the extracted pack");
                    try (InputStream in = seven.getInputStream(entry); FileOutputStream out = new FileOutputStream(temp)) {
                        copy(in, out, entry.getSize(), "Extracting OoT Reloaded", cancel, progress);
                    }
                    break;
                }
            }
            if (!temp.isFile()) throw new IOException("Missing O2R texture pack");
            progress.update("Checking textures", 0, 0, 0, 0);
            if (!PACK_SHA.equals(BundledMlAssets.hash(temp))) throw new IOException("Texture checksum mismatch");
            MissingLinkHd.check(cancel);
            if (!temp.renameTo(pack)) throw new IOException("Could not install textures");
        } finally {
            archive.delete();
            temp.delete();
        }
    }
}
