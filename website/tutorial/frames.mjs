// Draws a tutorial picture by picture into a lossless video: frames.mjs URL OUT.mkv STILLS_PREFIX. With STILLS set, only one picture per step.
import { spawn } from "node:child_process";
import { browser } from "../../tests/packer/cdp.mjs";
const [url, out, stills] = process.argv.slice(2), tall = url.endsWith("pack-phone"), [width, height] = tall ? [720, 940] : [1280, 720], fps = 20;
const b = await browser({ width, height });
await b.open(url); await b.until("window.ready"); const length = await b.eval("length_");
if (process.env.STILLS) {
  let step = 0; const ends = [];
  for (let t = 0; t < length; t += .1) { const i = await b.eval(`show(${t})`); if (i !== step) ends.push(t); step = i; } ends.push(length);
  for (const [i, t] of ends.entries()) { await b.eval(`show(${t - .45})`); await b.shot(`${stills}-${String(i + 1).padStart(2, "0")}.png`); }
} else {
  const f = spawn("ffmpeg", ["-v", "error", "-y", "-f", "image2pipe", "-framerate", `${fps}`, "-c:v", "png", "-i", "-", "-c:v", "libx264rgb", "-qp", "0", "-preset", "ultrafast", out], { stdio: ["pipe", "inherit", "inherit"] });
  for (let n = 0; n < length * fps; ++n) { await b.eval(`show(${n / fps})`); const { data } = await b.send("Page.captureScreenshot", { format: "png" }); if (!f.stdin.write(Buffer.from(data, "base64"))) await new Promise((r) => f.stdin.once("drain", r)); }
  f.stdin.end(); await new Promise((r) => f.on("close", r));
}
if (b.log.length) console.log(b.log.join("\n"));
await b.close(); console.log(`${length.toFixed(1)} s`);
