import { spawnSync } from "node:child_process";
import { builtinPlugins, root } from "./builtin-plugins.mjs";

const cli = process.env.npm_execpath;
if (!cli) throw new Error("请通过 pnpm build:plugins 运行");
for (const plugin of builtinPlugins()) {
  const result = spawnSync(process.execPath, [cli, "--filter", plugin.packageName, "build"], { cwd: root, stdio: "inherit" });
  if (result.error) throw result.error;
  if (result.status !== 0) process.exit(result.status ?? 1);
}
