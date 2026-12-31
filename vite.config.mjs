import { defineConfig } from "vite";
import tailwindcss from "@tailwindcss/vite";
import fs from "fs";
import path from "path";

export default defineConfig({
    root: "src/web",
    build: {
        outDir: "../../build/web",
        assetsDir: ".",
        rollupOptions: {
            output: {
                entryFileNames: `[name].js`,
                chunkFileNames: `[name].js`,
                assetFileNames: `[name].[ext]`,
            },
        },
    },
    plugins: [
        tailwindcss(),
        {
            // Vite builds index.js and index.css. The pages are copied as written, because they
            // name those two files directly, and the JSON loses its whitespace. Nothing else is
            // minified: the display serves every file gzipped (build/scripts/gzip_littlefs.py).
            name: "copy-html-json",
            closeBundle() {
                const srcDir = path.resolve(__dirname, "src/web");
                const destDir = path.resolve(__dirname, "build/web");
                fs.mkdirSync(destDir, { recursive: true });

                for (const file of fs.readdirSync(srcDir)) {
                    const content = fs.readFileSync(
                        path.join(srcDir, file),
                        "utf8",
                    );
                    const destPath = path.join(destDir, file);
                    if (file.endsWith(".json")) {
                        fs.writeFileSync(
                            destPath,
                            JSON.stringify(JSON.parse(content)),
                            "utf8",
                        );
                    }
                    if (file.endsWith(".html")) {
                        fs.writeFileSync(destPath, content, "utf8");
                    }
                }
            },
        },
    ],
});
