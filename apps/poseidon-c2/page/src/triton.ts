import {
  create,
  type DescMessage,
  fromBinary,
  getOption,
  type MessageInitShape,
  type MessageShape,
  toBinary,
} from "@bufbuild/protobuf";
import {
  type ChangeEventBatch,
  ChangeEventBatchSchema,
  operation,
  type ReplyHeader,
  RequestHeaderSchema,
  ResultCode,
  type Summary,
  SummarySchema,
} from "./generated/poseidon/triton/v1/triton_pb";

export class NoAnswer extends Error {}

const pagesAtOnce = 3;
const readsAtOnce = 3;
const readWaitsSeconds = 5;
const stopWaitsSeconds = 2;
const stationAnswersWithinMs = 10_000;
const waiting: (() => void)[] = [];
let reading = 0;

async function inTurn<T>(read: () => Promise<T>): Promise<T> {
  if (reading === readsAtOnce) await new Promise<void>((go) => waiting.push(go));
  else reading += 1;
  try {
    return await read();
  } finally {
    const next = waiting.shift();
    if (next) next();
    else reading -= 1;
  }
}

async function post(path: string, body: Uint8Array, waitSeconds: number) {
  try {
    const response = await fetch(path, {
      method: "POST",
      headers: { Prefer: `wait=${waitSeconds}` },
      body: body as Uint8Array<ArrayBuffer>,
      signal: AbortSignal.timeout(stationAnswersWithinMs),
    });
    return { status: response.status, bytes: new Uint8Array(await response.arrayBuffer()) };
  } catch {
    throw new NoAnswer("Poseidon C2 does not answer");
  }
}

async function send<Request extends DescMessage, Reply extends DescMessage>(
  robot: string,
  request: Request,
  reply: Reply,
  fields: MessageInitShape<Request>,
  requestId: Uint8Array,
  waitSeconds: number,
): Promise<MessageShape<Reply>> {
  const header = create(RequestHeaderSchema, { requestId });
  const message = create(request, { ...fields, header } as MessageInitShape<Request>);
  const { status, bytes } = await post(
    `/poseidon/${robot}/v1/${getOption(request, operation).key}`,
    toBinary(request, message),
    waitSeconds,
  );
  if (status === 504) throw new NoAnswer("the robot does not answer");
  if (status !== 200) throw new Error(new TextDecoder().decode(bytes));
  const answer = fromBinary(reply, bytes) as MessageShape<Reply> & { header?: ReplyHeader };
  if (answer.header && answer.header.code !== ResultCode.OK) {
    throw new Error(answer.header.message || ResultCode[answer.header.code]);
  }
  return answer;
}

const newId = () => crypto.getRandomValues(new Uint8Array(16));

export const read = <Request extends DescMessage, Reply extends DescMessage>(
  robot: string,
  request: Request,
  reply: Reply,
  fields = {} as MessageInitShape<Request>,
) => inTurn(() => send(robot, request, reply, fields, newId(), readWaitsSeconds));

export async function insist<Request extends DescMessage, Reply extends DescMessage>(
  robot: string,
  request: Request,
  reply: Reply,
  stillWanted: () => boolean,
) {
  const requestId = newId();
  for (;;) {
    try {
      return await send(robot, request, reply, {} as MessageInitShape<Request>, requestId, stopWaitsSeconds);
    } catch (error) {
      if (!(error instanceof NoAnswer) || !stillWanted()) throw error;
      await new Promise((resume) => setTimeout(resume, 200));
    }
  }
}

const holdPlace = (place: number) =>
  new Promise<boolean>((taken) => {
    void navigator.locks.request(`page ${place}`, { ifAvailable: true }, (lock) => {
      taken(lock !== null);
      return lock && new Promise(() => {});
    });
  });

export async function takesAPlace() {
  for (let place = 0; place < pagesAtOnce; ++place) {
    if (await holdPlace(place)) return true;
  }
  return false;
}

export type Heard = { summary: Summary } | { events: ChangeEventBatch };

const heardOn: Record<string, (bytes: Uint8Array) => Heard> = {
  summary: (bytes) => ({ summary: fromBinary(SummarySchema, bytes) }),
  events: (bytes) => ({ events: fromBinary(ChangeEventBatchSchema, bytes) }),
};

export function listen(hear: (robot: string, heard: Heard) => void, connected: (yes: boolean) => void) {
  let source: EventSource;
  let again: ReturnType<typeof setTimeout>;
  const open = () => {
    source = new EventSource("/status");
    source.onopen = () => connected(true);
    source.onerror = () => {
      connected(false);
      if (source.readyState === EventSource.CLOSED) again = setTimeout(open, 1000);
    };
    source.onmessage = ({ data }: MessageEvent<string>) => {
      const [key = "", hex = ""] = data.split(" ");
      const [, robot = "", , , topic = ""] = key.split("/");
      const decode = heardOn[topic];
      if (decode) hear(robot, decode(Uint8Array.fromHex(hex)));
    };
  };
  open();
  return () => {
    clearTimeout(again);
    source.close();
  };
}
