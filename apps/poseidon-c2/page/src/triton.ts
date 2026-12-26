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

const pagesAtOnce = 2;
const readsAtOnce = 2;
export const readWaitsSeconds = 5;
const stationAnswersWithinMs = 10_000;
let turn = 0;

export const me = { name: "" };

export class Refused extends Error {
  constructor(
    readonly code: ResultCode,
    message: string,
  ) {
    super(message || ResultCode[code]);
  }
}

export const reason = (error: unknown) => (error instanceof Error ? error.message : String(error));

export const inTurn = <T>(read: () => Promise<T>) => navigator.locks.request(`read ${turn++ % readsAtOnce}`, read);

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
    throw new Error("Poseidon C2 does not answer");
  }
}

export async function send<Request extends DescMessage, Reply extends DescMessage>(
  robot: string,
  request: Request,
  reply: Reply,
  fields: MessageInitShape<Request>,
  requestId: Uint8Array,
  waitSeconds: number,
  principal = me.name,
): Promise<MessageShape<Reply>> {
  const header = create(RequestHeaderSchema, { requestId, principal });
  const message = create(request, { ...fields, header } as MessageInitShape<Request>);
  const { status, bytes } = await post(
    `/poseidon/${robot}/v1/${getOption(request, operation).key}`,
    toBinary(request, message),
    waitSeconds,
  );
  if (status === 504) throw new Error("the robot does not answer");
  if (status !== 200) throw new Error(new TextDecoder().decode(bytes));
  let answer: MessageShape<Reply> & { header?: ReplyHeader };
  try {
    answer = fromBinary(reply, bytes) as typeof answer;
  } catch {
    throw new Error("the reply cannot be read");
  }
  if (answer.header && answer.header.code !== ResultCode.OK) {
    throw new Refused(answer.header.code, answer.header.message);
  }
  return answer;
}

export const isRobotId = (text: string) => /^[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}$/.test(text);
export const newId = () => crypto.getRandomValues(new Uint8Array(16));

export const ask = <Request extends DescMessage, Reply extends DescMessage>(
  robot: string,
  request: Request,
  reply: Reply,
  fields = {} as MessageInitShape<Request>,
  principal = me.name,
) => inTurn(() => send(robot, request, reply, fields, newId(), readWaitsSeconds, principal));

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

const fromHex = (hex: string) => Uint8Array.from(hex.match(/../g) ?? [], (byte) => parseInt(byte, 16));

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
      if (decode && isRobotId(robot)) hear(robot, decode(fromHex(hex)));
    };
  };
  open();
  return () => {
    clearTimeout(again);
    source.close();
  };
}
