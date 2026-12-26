import { KeyRole, type KeySpec, PortDirection, type PortSpec, TypeKind } from "./generated/poseidon/triton/v1/triton_pb";
import { type Types, typeText } from "./value";

export function offers({ type, direction }: PortSpec, types: Types, keys: KeySpec[], own: ReadonlyMap<string, string>) {
  if (direction === PortDirection.OUTPUT) {
    return keys
      .filter((key) => key.role !== KeyRole.TELEMETRY && typeText(key.type) === typeText(type))
      .map(({ name }) => `$${name}`);
  }
  const inside = type?.kind === TypeKind.OPTIONAL ? type.element : type;
  const literals = inside?.kind === TypeKind.BOOL ? ["true", "false"] : (types.get(inside?.name ?? "")?.labels ?? []);
  const known = [...keys.map((key) => [key.name, typeText(key.type)] as const), ...own];
  const fits = known.filter(([, word]) => word === typeText(type) || word === typeText(inside));
  return [...literals, ...fits.map(([name]) => `$${name}`)];
}
