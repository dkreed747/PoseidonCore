import react from "@vitejs/plugin-react";
import { defineConfig } from "vite";

const station = "http://localhost:8600";

export default defineConfig({
  plugins: [react()],
  build: { license: { fileName: "licenses.md" } },
  server: {
    proxy: Object.fromEntries(
      ["/status", "/poseidon"].map((path) => [
        path,
        { target: station, changeOrigin: true, headers: { origin: station } },
      ]),
    ),
  },
});
