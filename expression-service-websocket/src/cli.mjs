import { startExpressionWebSocketServer } from "./index.mjs";

async function main() {
  const args = process.argv.slice(2);
  let executable;
  let port = 0;
  const allowedOrigins = [];
  for (let index = 0; index < args.length; index += 1) {
    const option = args[index];
    const value = args[++index];
    if (value === undefined) {
      throw new Error(`Missing value for ${option}`);
    }
    if (option === "--server") {
      executable = value;
    } else if (option === "--origin") {
      allowedOrigins.push(value);
    } else if (option === "--port") {
      port = Number(value);
    } else {
      throw new Error(`Unknown option: ${option}`);
    }
  }
  const server = await startExpressionWebSocketServer({
    executable,
    allowedOrigins,
    port
  });
  console.log(JSON.stringify({ type: "ready", url: server.url }));
  const stop = async () => {
    await server.close();
    process.exitCode = 0;
  };
  process.once("SIGINT", stop);
  process.once("SIGTERM", stop);
}

main().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
