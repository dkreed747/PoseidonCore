import type { Robot } from "./robot";
import { remember } from "./setting";
import { me } from "./triton";

export function ControlForm({ robot }: { robot: Robot }) {
  const take = (form: FormData) => {
    me.name = String(form.get("name"));
    remember("name", me.name);
    return robot.giveControlTo(me.name);
  };
  return (
    <div className="control">
      {robot.isMine ? (
        <button onClick={() => void robot.giveControlTo("")}>Give up control</button>
      ) : (
        <form
          onSubmit={(event) => {
            event.preventDefault();
            void take(new FormData(event.currentTarget));
          }}
        >
          <label>
            Your name in the robot's authority file{" "}
            <input name="name" defaultValue={me.name} required maxLength={64} pattern="[A-Za-z0-9_\-]+" />
          </label>{" "}
          <button>Take control</button>
        </form>
      )}
      {robot.controlTrouble && <p className="alarm">{robot.controlTrouble}</p>}
    </div>
  );
}
