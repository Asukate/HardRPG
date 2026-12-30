export const engineLabels = {
  xp: "RPG Maker XP",
  "xp-essentials": "RPG Maker XP (Pokémon Essentials)",
  vx: "RPG Maker VX",
  "vx-ace": "RPG Maker VX Ace",
  mv: "RPG Maker MV",
  mz: "RPG Maker MZ",
  "2000-2003": "RPG Maker 2000/2003",
  dante98: "RPG Maker Dante 98",
} as const;
export type Engine = keyof typeof engineLabels;

export const shortEngineLabels: Record<Engine, string> = {
  xp: "XP", "xp-essentials": "XP", vx: "VX", "vx-ace": "VX Ace", mv: "MV", mz: "MZ", "2000-2003": "2000/2003", dante98: "Dante 98",
};

export const statusLabels = { runs: "Runs", partial: "Has problems", broken: "Does not work", untested: "Not tried yet" } as const;
export type Status = keyof typeof statusLabels;
export const statusMeaning: Record<Status, string> = {
  runs: "It plays well.",
  partial: "It plays, with some problems.",
  broken: "It does not start, or it stops early.",
  untested: "Own this game? Try it and tell us how it runs.",
};

export interface KnownGame {
  id: string;
  title: string;
  engine: Engine;
  status: Status;
  edition?: string;
  developer?: string;
  /** Shown only after the visitor asks for 18+ games. */
  adult?: boolean;
  /** Somebody played it to its ending. */
  completed?: boolean;
  fpsText?: string;
  /** The HardRPG version of the latest result. */
  version?: string;
  notes?: string;
  issues: number[];
  links: { store: string; url: string }[];
}
