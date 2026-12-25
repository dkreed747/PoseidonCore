import { Setting } from "./setting";

const night = matchMedia("(prefers-color-scheme: dark)");

export const theme = new Setting("theme", ["light", "dark"], night.matches ? "dark" : "light");

const paint = () => (document.documentElement.dataset.theme = theme.get());
theme.follow(paint);
paint();
