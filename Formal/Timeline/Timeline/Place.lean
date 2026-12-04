/-
  The play list's rules for a drop addressed by row: in front of a clip,
  behind a clip, or onto the gap in front of a clip. They replace `panelDrop`
  and `reorderBefore` of `Current.lean`. The functions follow `planPlace` and
  `planMove` in `Source/Engine/PlayList/PlayListLayout.h`.

  The rule is neither Ripple nor Push. The gap at the drop site is free
  space: the new clip uses it. What the gap lacks, everything behind moves
  by, in one piece, so every other gap is content. This file says what that
  keeps and what it gives up.

  Left out: the engine's tolerance of a microsecond, and its stable sort by
  start after the placement. Without overlap the result is in order as it
  is (`placeBetween_seq`).
-/
import Timeline.Current

namespace Timeline

/-! ### Helpers -/

theorem trackEnd_le {tr : Track} {b : Nat} (h : ∀ c ∈ tr, c.stop ≤ b) : trackEnd tr ≤ b := by
  induction tr with
  | nil => simp [trackEnd]
  | cons c rest ih =>
    have h1 := h c List.mem_cons_self
    have h2 := ih (fun x hx => h x (List.mem_cons_of_mem _ hx))
    show c.stop + (trackEnd rest - c.stop) ≤ b
    omega

theorem Clip.plays_unshift {c : Clip} {id k t d : Nat} (hd : d ≤ c.start) (h : c.Plays id k t) :
    (c.unshift d).Plays id k (t - d) := by
  simp only [Clip.Plays, Clip.unshift] at *; omega

theorem map_shift_zero (l : Track) : l.map (Clip.shift 0) = l := by
  induction l with
  | nil => rfl
  | cons c rest ih => simp [Clip.shift, ih]

/-- A clip between two parts of a sequence that it clears on both sides. -/
theorem seq_insert {pre post : Track} {m : Clip} (hpre : Seq pre) (hpost : Seq post)
    (h1 : ∀ x ∈ pre, x.stop ≤ m.start) (h2 : ∀ y ∈ post, m.stop ≤ y.start) :
    Seq (pre ++ m :: post) := by
  rw [seq_append]
  refine ⟨hpre, (seq_cons _ _).mpr ⟨h2, hpost⟩, ?_⟩
  intro x hx y hy
  have hxm := h1 x hx
  rcases List.mem_cons.mp hy with rfl | hy
  · exact hxm
  · have := h2 y hy; simp only [Clip.stop] at *; omega

theorem seq_map_unshift {l : Track} (k : Nat) (h : Seq l) (hk : ∀ c ∈ l, k ≤ c.start) :
    Seq (l.map (Clip.unshift k)) := by
  induction l with
  | nil => simp
  | cons c rest ih =>
    rw [seq_cons] at h
    rw [List.map_cons, seq_cons]
    refine ⟨?_, ih h.2 (fun x hx => hk x (List.mem_cons_of_mem _ hx))⟩
    intro d hd
    obtain ⟨x, hx, rfl⟩ := List.mem_map.mp hd
    have h1 := h.1 x hx
    have h2 := hk x (List.mem_cons_of_mem _ hx)
    have h3 := hk c List.mem_cons_self
    simp only [Clip.unshift, Clip.stop] at *; omega

theorem openGap_prefix {ins : Track} {t L : Nat} {pre : Track} (post : Track)
    (h : ∀ x ∈ pre, x.stop ≤ t) : openGap ins t L (pre ++ post) = pre ++ openGap ins t L post := by
  induction pre with
  | nil => rfl
  | cons x rest ih =>
    rw [List.cons_append, openGap_before (h x List.mem_cons_self),
      ih (fun y hy => h y (List.mem_cons_of_mem _ hy)), List.cons_append]

/-! ### Placing a clip between two parts of the play list -/

/-- `PlayListPlace`. -/
inductive Place where
  | before
  | after
  | intoGap
deriving DecidableEq, Repr

/-- What the gap between `pre` and the clip `c` behind it lacks for the new
    clip. Zero when the clip fits. `trackEnd pre` is the engine's
    `furthestEndBefore`. -/
def lack (n : Clip) (pre : Track) (c : Clip) : Nat := n.len - (c.start - trackEnd pre)

/-- `planPlace`, for a new clip that goes between `pre` and `post`.

    - before: it ends where the first clip of `post` starts, if the gap has
      room; else it starts where the gap starts and `post` moves by what the
      gap lacks.
    - after: it starts where the gap starts, and `post` moves by what the gap
      lacks.
    - intoGap: it starts where the gap starts and `post` follows it directly,
      to the left or to the right.

    The gap starts at `c.start - (c.start - trackEnd pre)`, the smaller of
    `trackEnd pre` and `c.start`: a clip of `pre` may reach past `c`. -/
def placeBetween (p : Place) (n : Clip) (pre post : Track) : Track :=
  match post with
  | [] => pre ++ [{ n with start := trackEnd pre }]
  | c :: rest =>
    match p with
    | .before =>
      if n.len ≤ c.start - trackEnd pre then
        pre ++ { n with start := c.start - n.len } :: c :: rest
      else
        pre ++ { n with start := c.start - (c.start - trackEnd pre) } ::
          (c :: rest).map (Clip.shift (lack n pre c))
    | .after =>
      pre ++ { n with start := c.start - (c.start - trackEnd pre) } ::
        (c :: rest).map (Clip.shift (lack n pre c))
    | .intoGap =>
      if n.len ≤ c.start - trackEnd pre then
        pre ++ { n with start := c.start - (c.start - trackEnd pre) } ::
          (c :: rest).map (Clip.unshift (c.start - trackEnd pre - n.len))
      else
        pre ++ { n with start := c.start - (c.start - trackEnd pre) } ::
          (c :: rest).map (Clip.shift (lack n pre c))

/-- The same by row: before the clip at index `i`, behind it, or into the
    gap in front of it. An index past the end means behind the last clip. -/
def place (p : Place) (n : Clip) (i : Nat) (tr : Track) : Track :=
  match p with
  | .after => placeBetween p n (tr.take (i + 1)) (tr.drop (i + 1))
  | _ => placeBetween p n (tr.take i) (tr.drop i)

/-! ### What every place keeps -/

/-- The shape of every outcome: the clips in front untouched, the new clip
    whole, and the clips behind, each still sounding somewhere. -/
theorem placeBetween_shape (p : Place) (n : Clip) {pre post : Track} (h : Seq (pre ++ post)) :
    ∃ m post', placeBetween p n pre post = pre ++ m :: post' ∧
      m.id = n.id ∧ m.src = n.src ∧ m.len = n.len ∧
      ∀ id k t, Plays post id k t → ∃ t', Plays post' id k t' := by
  obtain ⟨_, hpost, hx⟩ := seq_append.mp h
  cases post with
  | nil => exact ⟨_, [], rfl, rfl, rfl, rfl, fun _ _ _ hp => absurd hp (plays_nil _ _ _)⟩
  | cons c rest =>
    have hshift : ∀ d id k t, Plays (c :: rest) id k t →
        ∃ t', Plays ((c :: rest).map (Clip.shift d)) id k t' :=
      fun d id k t hp => ⟨t + d, plays_map_shift.mpr ⟨t, hp, rfl⟩⟩
    cases p with
    | before =>
      simp only [placeBetween]
      split
      · exact ⟨_, _, rfl, rfl, rfl, rfl, fun id k t hp => ⟨t, hp⟩⟩
      · exact ⟨_, _, rfl, rfl, rfl, rfl, hshift _⟩
    | after => exact ⟨_, _, rfl, rfl, rfl, rfl, hshift _⟩
    | intoGap =>
      simp only [placeBetween]
      split
      · refine ⟨_, _, rfl, rfl, rfl, rfl, ?_⟩
        intro id k t ⟨y, hy, hp⟩
        have hcy : c.start ≤ y.start := by
          rcases List.mem_cons.mp hy with rfl | hy
          · exact Nat.le_refl _
          · have := ((seq_cons _ _).mp hpost).1 y hy; simp only [Clip.stop] at this; omega
        exact ⟨_, _, List.mem_map.mpr ⟨y, hy, rfl⟩, Clip.plays_unshift (by omega) hp⟩
      · exact ⟨_, _, rfl, rfl, rfl, rfl, hshift _⟩

/-- P1: everything that sounded still sounds. -/
theorem placeBetween_material (p : Place) (n : Clip) {pre post : Track} (h : Seq (pre ++ post)) :
    Material (pre ++ post) (placeBetween p n pre post) := by
  obtain ⟨m, post', he, _, _, _, hp⟩ := placeBetween_shape p n h
  intro id k t hplay
  rw [he]
  rcases (plays_append _ _ _ _ _).mp hplay with h1 | h2
  · exact ⟨t, (plays_append _ _ _ _ _).mpr (Or.inl h1)⟩
  · obtain ⟨t', ht'⟩ := hp id k t h2
    exact ⟨t', (plays_append _ _ _ _ _).mpr (Or.inr ((plays_cons _ _ _ _ _).mpr (Or.inr ht')))⟩

/-- P7: the clips in front of the place sound when they did. -/
theorem placeBetween_pastKept (p : Place) (n : Clip) {pre post : Track} (h : Seq (pre ++ post))
    {id k t : Nat} (hplay : Plays pre id k t) : Plays (placeBetween p n pre post) id k t := by
  obtain ⟨m, post', he, _⟩ := placeBetween_shape p n h
  rw [he]
  exact (plays_append _ _ _ _ _).mpr (Or.inl hplay)

/-- P3: no overlap, and the order of the rows is the order in time. This is
    what `panelDrop` did not keep (`panelDrop_overlaps`). -/
theorem placeBetween_seq (p : Place) (n : Clip) {pre post : Track} (h : Seq (pre ++ post)) :
    Seq (placeBetween p n pre post) := by
  obtain ⟨hpre, hpost, hx⟩ := seq_append.mp h
  have hend : ∀ x ∈ pre, x.stop ≤ trackEnd pre := fun x hx => le_trackEnd hx
  cases post with
  | nil => exact seq_insert hpre seq_nil hend (by simp)
  | cons c rest =>
    have hE : trackEnd pre ≤ c.start := trackEnd_le (fun x hx' => hx x hx' c List.mem_cons_self)
    have hc : ∀ y ∈ c :: rest, c.start ≤ y.start := by
      intro y hy
      rcases List.mem_cons.mp hy with rfl | hy
      · exact Nat.le_refl _
      · have := ((seq_cons _ _).mp hpost).1 y hy; simp only [Clip.stop] at this; omega
    have hshift : ∀ s, s ≤ trackEnd pre → trackEnd pre ≤ s →
        Seq (pre ++ { n with start := s } :: (c :: rest).map (Clip.shift (lack n pre c))) := by
      intro s hs1 hs2
      refine seq_insert hpre (seq_map_shift _ hpost) ?_ ?_
      · intro x hx; have := hend x hx; simp only; omega
      · intro y hy
        obtain ⟨z, hz, rfl⟩ := List.mem_map.mp hy
        have := hc z hz
        simp only [Clip.stop, Clip.shift, lack]; omega
    cases p with
    | before =>
      simp only [placeBetween]
      split
      · refine seq_insert hpre hpost ?_ ?_
        · intro x hx; have := hend x hx; simp only; omega
        · intro y hy; have := hc y hy; simp only [Clip.stop]; omega
      · exact hshift _ (by omega) (by omega)
    | after => exact hshift _ (by omega) (by omega)
    | intoGap =>
      simp only [placeBetween]
      split
      · refine seq_insert hpre (seq_map_unshift _ hpost ?_) ?_ ?_
        · intro y hy; have := hc y hy; omega
        · intro x hx; have := hend x hx; simp only; omega
        · intro y hy
          obtain ⟨z, hz, rfl⟩ := List.mem_map.mp hy
          have := hc z hz
          simp only [Clip.stop, Clip.unshift]; omega
      · exact hshift _ (by omega) (by omega)

theorem placeBetween_separation (p : Place) (n : Clip) {pre post : Track}
    (h : Seq (pre ++ post)) : Separation (placeBetween p n pre post) :=
  (placeBetween_seq p n h).overlapFree

theorem place_seq (p : Place) (n : Clip) (i : Nat) {tr : Track} (h : Seq tr) :
    Seq (place p n i tr) := by
  have hs : ∀ k, Seq (tr.take k ++ tr.drop k) := fun k => by rw [List.take_append_drop]; exact h
  cases p
  · exact placeBetween_seq .before n (hs i)
  · exact placeBetween_seq .after n (hs (i + 1))
  · exact placeBetween_seq .intoGap n (hs i)

/-! ### Where the rule stands between Ripple and Push -/

/-- Behind a clip: the new clip follows it, and what is behind moves in one
    piece by what the gap lacks. A drop in front of a clip that does not fit
    and a drop onto a gap that is too short come to the same. -/
theorem placeBetween_after {n : Clip} {pre : Track} {c : Clip} {rest : Track}
    (hE : trackEnd pre ≤ c.start) :
    placeBetween .after n pre (c :: rest) =
      pre ++ { n with start := trackEnd pre } :: (c :: rest).map (Clip.shift (lack n pre c)) := by
  have e : c.start - (c.start - trackEnd pre) = trackEnd pre := by omega
  simp only [placeBetween, e]

theorem lack_le (n : Clip) (pre : Track) (c : Clip) : lack n pre c ≤ n.len := by
  unfold lack; omega

/-- With room in the gap nothing moves at all: the conflict is avoided, not
    decided. -/
theorem placeBetween_before_fits {n : Clip} {pre : Track} {c : Clip} {rest : Track}
    (h : n.len ≤ c.start - trackEnd pre) :
    placeBetween .before n pre (c :: rest) =
      pre ++ { n with start := c.start - n.len } :: c :: rest := by
  simp [placeBetween, h]

theorem placeBetween_after_fits {n : Clip} {pre : Track} {c : Clip} {rest : Track}
    (hE : trackEnd pre ≤ c.start) (h : n.len ≤ c.start - trackEnd pre) :
    placeBetween .after n pre (c :: rest) = pre ++ { n with start := trackEnd pre } :: c :: rest := by
  have e : lack n pre c = 0 := by unfold lack; omega
  rw [placeBetween_after hE, e, map_shift_zero]

/-- The move is the least one that goes in one piece: no smaller common
    shift of the clips behind clears the new clip. -/
theorem lack_least {n : Clip} {pre : Track} {c : Clip} {rest : Track} {d : Nat}
    (h : Seq (pre ++ { n with start := trackEnd pre } :: (c :: rest).map (Clip.shift d))) :
    lack n pre c ≤ d := by
  obtain ⟨_, h2, _⟩ := seq_append.mp h
  have := ((seq_cons _ _).mp h2).1 (c.shift d) (by simp)
  simp only [Clip.stop, Clip.shift, lack] at *; omega

/-- It lies between the two: no clip moves less than under Push, none more
    than the new clip's length, which is Ripple's move. -/
theorem push_le_place {n : Clip} {pre : Track} {c : Clip} {rest : Track}
    (hE : trackEnd pre ≤ c.start) (h : Seq (c :: rest)) :
    StartsLE (pushRight (trackEnd pre + n.len) (c :: rest))
      ((c :: rest).map (Clip.shift (lack n pre c))) := by
  refine pushRight_le_shift h ?_
  intro x hx
  have hcx : c.start ≤ x.start := by
    rcases List.mem_cons.mp hx with rfl | hx
    · exact Nat.le_refl _
    · have := ((seq_cons _ _).mp h).1 x hx; simp only [Clip.stop] at this; omega
  unfold lack; omega

/-- No gaps behind the drop site: it is Push. -/
theorem place_eq_push_of_tight {n : Clip} {pre : Track} {c : Clip} {rest : Track}
    (hE : trackEnd pre ≤ c.start) (hl : c.start - trackEnd pre < n.len) (h : Tight (c :: rest)) :
    (c :: rest).map (Clip.shift (lack n pre c)) = pushRight (trackEnd pre + n.len) (c :: rest) := by
  have e : trackEnd pre + n.len = c.start + lack n pre c := by unfold lack; omega
  rw [e, pushRight_tight rest c (lack n pre c) (by unfold lack; omega) h]

/-- No gap at the drop site: it is Ripple, whatever the gaps behind, and the
    three places are one. -/
theorem placeBetween_eq_ripple (p : Place) {n : Clip} {pre : Track} {c : Clip} {rest : Track}
    (hpre : ∀ x ∈ pre, x.stop ≤ c.start) (hE : trackEnd pre = c.start)
    (hn : 0 < n.len) (hc : 0 < c.len) :
    placeBetween p n pre (c :: rest) = ripple { n with start := c.start } (pre ++ c :: rest) := by
  have h1 : ¬ c.stop ≤ c.start := by simp only [Clip.stop]; omega
  have hr : ripple { n with start := c.start } (pre ++ c :: rest) =
      pre ++ { n with start := c.start } :: (c :: rest).map (Clip.shift n.len) := by
    unfold ripple
    rw [openGap_prefix _ hpre, openGap_at h1 (Nat.le_refl _)]
    rfl
  have hno : ¬ n.len ≤ 0 := by omega
  rw [hr]
  cases p <;> simp [placeBetween, lack, hE, hno]

/-- No jump: a clip that starts a tick later never ends up earlier. `s` is
    the start of the clip behind the drop site, `e` the end of the clips in
    front, `len` the new clip's length. `panelDrop` broke this. -/
theorem place_no_jump (e len s : Nat) : s + (len - (s - e)) ≤ (s + 1) + (len - (s + 1 - e)) := by
  omega

/-- The tracks of `panelDrop`'s jump: the clip behind the gap moves a tick
    with three ticks of gap and stays with four. -/
example : place .after ⟨9, 0, 0, 4⟩ 0 [⟨1, 0, 0, 4⟩, ⟨2, 7, 0, 4⟩] =
    [⟨1, 0, 0, 4⟩, ⟨9, 4, 0, 4⟩, ⟨2, 8, 0, 4⟩] := by decide

example : place .after ⟨9, 0, 0, 4⟩ 0 [⟨1, 0, 0, 4⟩, ⟨2, 8, 0, 4⟩] =
    [⟨1, 0, 0, 4⟩, ⟨9, 4, 0, 4⟩, ⟨2, 8, 0, 4⟩] := by decide

/-- The track `panelDrop` left an overlap on. -/
example : place .before ⟨9, 0, 0, 4⟩ 0 [⟨1, 0, 0, 1⟩, ⟨2, 1, 0, 1⟩] =
    [⟨9, 0, 0, 4⟩, ⟨1, 4, 0, 1⟩, ⟨2, 5, 0, 1⟩] := by decide

/-- The second gap is content: a drop that the first gap lacks one tick for
    moves both clips behind by one tick. Push would use up the second gap as
    well and leave the last clip. -/
example : place .after ⟨9, 0, 0, 3⟩ 0 [⟨1, 0, 0, 2⟩, ⟨2, 4, 0, 2⟩, ⟨3, 8, 0, 2⟩] =
    [⟨1, 0, 0, 2⟩, ⟨9, 2, 0, 3⟩, ⟨2, 5, 0, 2⟩, ⟨3, 9, 0, 2⟩] := by decide

example : push ⟨9, 2, 0, 3⟩ [⟨1, 0, 0, 2⟩, ⟨2, 4, 0, 2⟩, ⟨3, 8, 0, 2⟩] =
    [⟨1, 0, 0, 2⟩, ⟨9, 2, 0, 3⟩, ⟨2, 5, 0, 2⟩, ⟨3, 8, 0, 2⟩] := by decide

/-! ### Taking it back

Like Push, the rule forgets how wide the gap at the drop site was. -/

/-- A clip of two ticks placed behind the first clip, in front of the second
    or onto the gap between them: a second clip that followed directly and
    one that left a tick of room end up in the same place. -/
theorem place_not_injective (p : Place) :
    ∃ (n : Clip) (i : Nat) (tr₁ tr₂ : Track),
      Seq tr₁ ∧ Seq tr₂ ∧ tr₁ ≠ tr₂ ∧ place p n i tr₁ = place p n i tr₂ := by
  cases p
  · exact ⟨⟨9, 0, 0, 2⟩, 1, [⟨1, 0, 0, 1⟩, ⟨2, 1, 0, 1⟩], [⟨1, 0, 0, 1⟩, ⟨2, 2, 0, 1⟩],
      by simp [Clip.stop], by simp [Clip.stop], by decide, by decide⟩
  · exact ⟨⟨9, 0, 0, 2⟩, 0, [⟨1, 0, 0, 1⟩, ⟨2, 1, 0, 1⟩], [⟨1, 0, 0, 1⟩, ⟨2, 2, 0, 1⟩],
      by simp [Clip.stop], by simp [Clip.stop], by decide, by decide⟩
  · exact ⟨⟨9, 0, 0, 2⟩, 1, [⟨1, 0, 0, 1⟩, ⟨2, 1, 0, 1⟩], [⟨1, 0, 0, 1⟩, ⟨2, 2, 0, 1⟩],
      by simp [Clip.stop], by simp [Clip.stop], by decide, by decide⟩

/-- So no remove rule takes a placement back; that is left to the undo
    history. -/
theorem place_no_undo (p : Place) :
    ¬ ∃ undo : Clip → Nat → Track → Track, ∀ n i tr, undo n i (place p n i tr) = tr := by
  rintro ⟨undo, h⟩
  obtain ⟨n, i, tr₁, tr₂, _, _, hne, heq⟩ := place_not_injective p
  exact hne (by rw [← h n i tr₁, ← h n i tr₂, heq])

/-! ### Moving a row: `planMove` -/

/-- The clips behind a clip `x` that leaves, each moved left by the time
    `x` alone covered in front of it. `covered` is how far the clips seen so
    far reach, `removed` what has gone so far. The hole in front of `y` runs
    from `covered` to the smaller of `y.start` and `x.stop`. -/
def liftBehind (x : Clip) (covered removed : Nat) : Track → Track
  | [] => []
  | y :: rest =>
    y.unshift (removed + (y.start - (y.start - x.stop) - covered)) ::
      liftBehind x (covered + (y.stop - covered))
        (removed + (y.start - (y.start - x.stop) - covered)) rest

/-- The clip `x` between `pre` and `post` leaves, and no gap: the time it
    alone covered goes. Behind it that is its length, less where the next
    clip overlapped it and where a clip in front reaches past its start. A
    clip that lies inside it comes up only by the part in front of that
    clip. -/
def lift (pre : Track) (x : Clip) (post : Track) : Track :=
  pre ++ liftBehind x (x.start + (trackEnd pre - x.start)) 0 post

def pickUp (i : Nat) (tr : Track) : Track :=
  match tr[i]? with
  | none => tr
  | some x => lift (tr.take i) x (tr.drop (i + 1))

/-- The places that are where the clip is: in front of or behind itself,
    directly behind the clip it follows, directly in front of the clip that
    follows it. -/
def stays (i : Nat) (p : Place) (j : Nat) (tr : Track) : Bool :=
  (j == i && p != .intoGap) ||
  (p == .after && j + 1 == i && tr[j]?.map Clip.stop == tr[i]?.map Clip.start) ||
  (p == .before && j == i + 1 && tr[j]?.map Clip.start == tr[i]?.map Clip.stop)

/-- `closeGapBefore`: the clip at index `j` and everything behind it move
    left by the gap in front of it. This is Delete on a gap row. -/
def closeGapBefore (j : Nat) (tr : Track) : Track :=
  match tr[j]? with
  | none => tr
  | some c => tr.take j ++ (tr.drop j).map (Clip.unshift (c.start - trackEnd (tr.take j)))

/-- Move the clip at index `i` to place `p` of the clip at index `j`, both
    indices as they are before the move.

    Onto the gap in front of itself or the gap behind itself the clip stays
    in its row and that gap closes. Picked up first, it would leave the gaps
    on its two sides as one, and the drop would take both. -/
def move (i : Nat) (p : Place) (j : Nat) (tr : Track) : Track :=
  match tr[i]? with
  | none => tr
  | some x =>
    if p = .intoGap ∧ (j = i ∨ j = i + 1) then closeGapBefore j tr
    else if stays i p j tr then tr
    else place p x (if i < j then j - 1 else j) (pickUp i tr)

/-! A play list without gaps stays without gaps under a move. -/

theorem tight_tail {c : Clip} {l : Track} (h : Tight (c :: l)) : Tight l := by
  cases l with
  | nil => trivial
  | cons x rest => exact h.2

theorem tight_prefix {pre post : Track} (h : Tight (pre ++ post)) : Tight pre := by
  induction pre with
  | nil => trivial
  | cons x pre' ih =>
    cases pre' with
    | nil => trivial
    | cons y pre'' =>
      rw [List.cons_append, List.cons_append] at h
      exact ⟨h.1, ih (by rw [List.cons_append]; exact h.2)⟩

theorem tight_suffix {pre post : Track} (h : Tight (pre ++ post)) : Tight post := by
  induction pre with
  | nil => exact h
  | cons x pre' ih => exact ih (tight_tail h)

theorem tight_cons {m : Clip} {l : Track} (h : ∀ y, l.head? = some y → y.start = m.stop)
    (hl : Tight l) : Tight (m :: l) := by
  cases l with
  | nil => trivial
  | cons y rest => exact ⟨h y rfl, hl⟩

theorem tight_start_le {c : Clip} {rest : Track} (h : Tight (c :: rest)) :
    ∀ y ∈ c :: rest, c.start ≤ y.start := by
  induction rest generalizing c with
  | nil => intro y hy; simp only [List.mem_singleton] at hy; subst hy; exact Nat.le_refl _
  | cons x rest ih =>
    intro y hy
    rcases List.mem_cons.mp hy with rfl | hy
    · exact Nat.le_refl _
    · have := ih h.2 y hy
      have := h.1
      simp only [Clip.stop] at *; omega

theorem tight_map_shift {l : Track} (d : Nat) (h : Tight l) : Tight (l.map (Clip.shift d)) := by
  induction l with
  | nil => trivial
  | cons c rest ih =>
    cases rest with
    | nil => trivial
    | cons x rest' =>
      refine tight_cons ?_ (ih h.2)
      intro y hy
      simp only [List.map_cons, List.head?_cons, Option.some.injEq] at hy
      subst hy
      have := h.1
      simp only [Clip.shift, Clip.stop] at *; omega

theorem tight_map_unshift {l : Track} (k : Nat) (h : Tight l) (hk : ∀ c ∈ l, k ≤ c.start) :
    Tight (l.map (Clip.unshift k)) := by
  induction l with
  | nil => trivial
  | cons c rest ih =>
    cases rest with
    | nil => trivial
    | cons x rest' =>
      refine tight_cons ?_ (ih h.2 (fun z hz => hk z (List.mem_cons_of_mem _ hz)))
      intro y hy
      simp only [List.map_cons, List.head?_cons, Option.some.injEq] at hy
      subst hy
      have h1 := h.1
      have h2 := hk c List.mem_cons_self
      simp only [Clip.unshift, Clip.stop] at *; omega

/-- Without gaps the clips in front of a clip end where it starts. -/
theorem trackEnd_tight {pre : Track} {c : Clip} {rest : Track} (h : Tight (pre ++ c :: rest))
    (hne : pre ≠ []) : trackEnd pre = c.start := by
  induction pre with
  | nil => exact absurd rfl hne
  | cons x pre' ih =>
    cases pre' with
    | nil =>
      have := h.1
      show x.stop + (0 - x.stop) = c.start
      omega
    | cons y pre'' =>
      rw [List.cons_append, List.cons_append] at h
      have h1 := h.1
      have h2 := ih (by rw [List.cons_append]; exact h.2) (by simp)
      have h3 : y.stop ≤ trackEnd (y :: pre'') := le_trackEnd List.mem_cons_self
      show x.stop + (trackEnd (y :: pre'') - x.stop) = c.start
      simp only [Clip.stop] at *; omega

/-- Two parts without gaps make one when the second starts where the first
    ends. -/
theorem tight_join {pre : Track} {m : Clip} {l : Track} (hpre : Tight pre) (hl : Tight (m :: l))
    (hm : pre = [] ∨ m.start = trackEnd pre) : Tight (pre ++ m :: l) := by
  induction pre with
  | nil => exact hl
  | cons x pre' ih =>
    have hm' : m.start = trackEnd (x :: pre') := by
      rcases hm with h | h
      · cases h
      · exact h
    cases pre' with
    | nil =>
      refine ⟨?_, hl⟩
      have : trackEnd [x] = x.stop + (0 - x.stop) := rfl
      omega
    | cons y pre'' =>
      refine ⟨hpre.1, ih hpre.2 (Or.inr ?_)⟩
      have h1 := hpre.1
      have h3 : y.stop ≤ trackEnd (y :: pre'') := le_trackEnd List.mem_cons_self
      have : trackEnd (x :: y :: pre'') = x.stop + (trackEnd (y :: pre'') - x.stop) := rfl
      simp only [Clip.stop] at *; omega

theorem placeBetween_tight (p : Place) (n : Clip) {pre post : Track} (h : Tight (pre ++ post))
    (hp : p = .after → pre ≠ [] ∨ post = []) : Tight (placeBetween p n pre post) := by
  have hpre := tight_prefix h
  have hpost := tight_suffix h
  cases post with
  | nil => exact tight_join hpre trivial (Or.inr rfl)
  | cons c rest =>
    have hc := tight_start_le hpost
    -- the clip behind the new one starts where the new one ends
    have key : ∀ (m : Clip) (l : Track), Tight l → (∀ y, l.head? = some y → y.start = m.stop) →
        (pre = [] ∨ m.start = trackEnd pre) → Tight (pre ++ m :: l) :=
      fun m l hl hh hm => tight_join hpre (tight_cons hh hl) hm
    have hE : pre = [] ∨ trackEnd pre = c.start := by
      by_cases hne : pre = []
      · exact Or.inl hne
      · exact Or.inr (trackEnd_tight h hne)
    have h0 : pre = [] → trackEnd pre = 0 := fun e => by rw [e]; rfl
    cases p with
    | before =>
      simp only [placeBetween]
      split
      · refine key _ _ hpost ?_ ?_
        · intro y hy
          simp only [List.head?_cons, Option.some.injEq] at hy
          subst hy
          simp only [Clip.stop]; omega
        · rcases hE with e | e
          · exact Or.inl e
          · right; simp only; omega
      · refine key _ _ (tight_map_shift _ hpost) ?_ ?_
        · intro y hy
          simp only [List.map_cons, List.head?_cons, Option.some.injEq] at hy
          subst hy
          rcases hE with e | e
          · have := h0 e; simp only [Clip.stop, Clip.shift, lack]; omega
          · simp only [Clip.stop, Clip.shift, lack]; omega
        · rcases hE with e | e
          · exact Or.inl e
          · right; simp only; omega
    | after =>
      have hne : pre ≠ [] := by
        rcases hp rfl with h | h
        · exact h
        · cases h
      have e := trackEnd_tight h hne
      simp only [placeBetween]
      refine key _ _ (tight_map_shift _ hpost) ?_ ?_
      · intro y hy
        simp only [List.map_cons, List.head?_cons, Option.some.injEq] at hy
        subst hy
        simp only [Clip.stop, Clip.shift, lack]; omega
      · right; simp only; omega
    | intoGap =>
      simp only [placeBetween]
      split
      · refine key _ _ (tight_map_unshift _ hpost ?_) ?_ ?_
        · intro y hy; have := hc y hy; omega
        · intro y hy
          simp only [List.map_cons, List.head?_cons, Option.some.injEq] at hy
          subst hy
          rcases hE with e | e
          · have := h0 e; simp only [Clip.stop, Clip.unshift]; omega
          · simp only [Clip.stop, Clip.unshift]; omega
        · rcases hE with e | e
          · exact Or.inl e
          · right; simp only; omega
      · refine key _ _ (tight_map_shift _ hpost) ?_ ?_
        · intro y hy
          simp only [List.map_cons, List.head?_cons, Option.some.injEq] at hy
          subst hy
          rcases hE with e | e
          · have := h0 e; simp only [Clip.stop, Clip.shift, lack]; omega
          · simp only [Clip.stop, Clip.shift, lack]; omega
        · rcases hE with e | e
          · exact Or.inl e
          · right; simp only; omega

theorem place_tight (p : Place) (n : Clip) (i : Nat) {tr : Track} (h : Tight tr) :
    Tight (place p n i tr) := by
  have hs : ∀ k, Tight (tr.take k ++ tr.drop k) := fun k => by rw [List.take_append_drop]; exact h
  cases p
  · exact placeBetween_tight .before n (hs i) (by intro e; cases e)
  · refine placeBetween_tight .after n (hs (i + 1)) ?_
    intro _
    cases tr with
    | nil => right; rfl
    | cons c rest => left; simp
  · exact placeBetween_tight .intoGap n (hs i) (by intro e; cases e)

theorem split_at {tr : Track} {i : Nat} {x : Clip} (h : tr[i]? = some x) :
    tr = tr.take i ++ x :: tr.drop (i + 1) := by
  induction tr generalizing i with
  | nil => simp at h
  | cons c rest ih =>
    cases i with
    | zero => simp at h; simp [h]
    | succ i =>
      simp only [List.getElem?_cons_succ] at h
      simp only [List.take_succ_cons, List.drop_succ_cons, List.cons_append]
      exact congrArg (c :: ·) (ih h)

theorem drop_at {tr : Track} {i : Nat} {x : Clip} (h : tr[i]? = some x) :
    tr.drop i = x :: tr.drop (i + 1) := by
  induction tr generalizing i with
  | nil => simp at h
  | cons c rest ih =>
    cases i with
    | zero => simp at h; simp [h]
    | succ i =>
      simp only [List.getElem?_cons_succ] at h
      simp only [List.drop_succ_cons]
      exact ih h

/-- Without gaps there is at most the gap in front of the first clip to
    close. -/
theorem closeGapBefore_tight (j : Nat) {tr : Track} (h : Tight tr) :
    Tight (closeGapBefore j tr) := by
  unfold closeGapBefore
  cases hx : tr[j]? with
  | none => exact h
  | some c =>
    simp only
    have h' : Tight (tr.take j ++ c :: tr.drop (j + 1)) := by rw [← split_at hx]; exact h
    rw [drop_at hx]
    have hpre := tight_prefix h'
    have hsuf := tight_suffix h'
    have hge := tight_start_le hsuf
    have ht := tight_map_unshift (c.start - trackEnd (tr.take j)) hsuf (by
      intro z hz; have := hge z hz; omega)
    rw [List.map_cons] at ht ⊢
    refine tight_join hpre ht ?_
    by_cases hne : tr.take j = []
    · exact Or.inl hne
    · right; have := trackEnd_tight h' hne; simp only [Clip.unshift]; omega

/-- Once the clips seen reach past the clip that leaves, nothing more goes. -/
theorem liftBehind_covered {x : Clip} {covered : Nat} (r : Nat) (l : Track)
    (h : x.stop ≤ covered) : liftBehind x covered r l = l.map (Clip.unshift r) := by
  induction l generalizing covered with
  | nil => rfl
  | cons y rest ih =>
    have e : r + (y.start - (y.start - x.stop) - covered) = r := by omega
    simp only [liftBehind, e, List.map_cons]
    rw [ih (by omega)]

theorem lift_tight {pre : Track} {x : Clip} {post : Track} (h : Tight (pre ++ x :: post)) :
    Tight (lift pre x post) := by
  have hpre := tight_prefix h
  cases post with
  | nil => simpa [lift, liftBehind] using hpre
  | cons y rest =>
    have hxy := tight_suffix h
    have hyr := tight_tail hxy
    have hstart := hxy.1
    have hy := tight_start_le hyr
    have hE : pre = [] ∨ trackEnd pre = x.start := by
      by_cases hne : pre = []
      · exact Or.inl hne
      · exact Or.inr (trackEnd_tight h hne)
    have h0 : pre = [] → trackEnd pre = 0 := fun e => by rw [e]; rfl
    have hc : x.start + (trackEnd pre - x.start) = x.start := by
      rcases hE with e | e
      · have := h0 e; omega
      · omega
    -- behind a clip that follows directly, all of it goes at once
    have key : liftBehind x (x.start + (trackEnd pre - x.start)) 0 (y :: rest) =
        (y :: rest).map (Clip.unshift x.len) := by
      have hr : 0 + (y.start - (y.start - x.stop) - x.start) = x.len := by
        simp only [Clip.stop] at *; omega
      rw [hc]
      simp only [liftBehind, hr, List.map_cons]
      rw [liftBehind_covered _ _ (by simp only [Clip.stop] at *; omega)]
    simp only [lift]
    rw [key]
    have ht := tight_map_unshift x.len hyr (by
      intro z hz; have := hy z hz; simp only [Clip.stop] at *; omega)
    rw [List.map_cons] at ht ⊢
    refine tight_join hpre ht ?_
    rcases hE with e | e
    · exact Or.inl e
    · right; simp only [Clip.unshift, Clip.stop] at *; omega

theorem pickUp_tight (i : Nat) {tr : Track} (h : Tight tr) : Tight (pickUp i tr) := by
  unfold pickUp
  cases hx : tr[i]? with
  | none => exact h
  | some x =>
    have h' := h
    rw [split_at hx] at h'
    exact lift_tight h'

/-- A move keeps a play list without gaps without gaps. The reorder before
    it did not: see `reorderBefore` in `Current.lean`. -/
theorem move_tight (i : Nat) (p : Place) (j : Nat) {tr : Track} (h : Tight tr) :
    Tight (move i p j tr) := by
  unfold move
  cases hx : tr[i]? with
  | none => exact h
  | some x =>
    simp only
    split
    · exact closeGapBefore_tight j h
    · split
      · exact h
      · exact place_tight p x _ (pickUp_tight i h)

/-- The track `reorderBefore` opened a hole in. -/
example : move 0 .before 2 [⟨1, 0, 0, 2⟩, ⟨2, 2, 0, 2⟩, ⟨3, 4, 0, 2⟩] =
    [⟨2, 0, 0, 2⟩, ⟨1, 2, 0, 2⟩, ⟨3, 4, 0, 2⟩] := by decide

/-! ### The engine's tests, in ticks

`PlayListTests.cpp`, "moving a play list item to another row leaves no gap",
with a length of four ticks and a short length of one: A, B and C back to
back and D behind a gap of seven ticks. The model gives what the tests
require. -/

def abcd : Track := [⟨1, 0, 0, 4⟩, ⟨2, 4, 0, 1⟩, ⟨3, 5, 0, 4⟩, ⟨4, 16, 0, 1⟩]

/-- A is moved into the gap: B and C close up, A follows C, D follows A. -/
example : move 0 .intoGap 3 abcd = [⟨2, 0, 0, 1⟩, ⟨3, 1, 0, 4⟩, ⟨1, 5, 0, 4⟩, ⟨4, 9, 0, 1⟩] := by
  decide

/-- A is moved behind C: it takes its length from the gap. -/
example : move 0 .after 2 abcd = [⟨2, 0, 0, 1⟩, ⟨3, 1, 0, 4⟩, ⟨1, 5, 0, 4⟩, ⟨4, 12, 0, 1⟩] := by
  decide

/-- A is moved in front of D: it ends where D starts. -/
example : move 0 .before 3 abcd = [⟨2, 0, 0, 1⟩, ⟨3, 1, 0, 4⟩, ⟨1, 8, 0, 4⟩, ⟨4, 12, 0, 1⟩] := by
  decide

/-- D is moved into the gap in front of itself: it follows C. -/
example : move 3 .intoGap 3 abcd = [⟨1, 0, 0, 4⟩, ⟨2, 4, 0, 1⟩, ⟨3, 5, 0, 4⟩, ⟨4, 9, 0, 1⟩] := by
  decide

/-- B is moved before A: the clips in front of the gap swap, D stays. -/
example : move 1 .before 0 abcd = [⟨2, 0, 0, 1⟩, ⟨1, 1, 0, 4⟩, ⟨3, 5, 0, 4⟩, ⟨4, 16, 0, 1⟩] := by
  decide

/-- In front of or behind itself, and where it is: nothing changes. -/
example : move 1 .before 1 abcd = abcd ∧ move 1 .after 1 abcd = abcd ∧
    move 1 .after 0 abcd = abcd ∧ move 1 .before 2 abcd = abcd := by decide

/-- "A row move reports every change it makes": A and B back to back, a gap
    as long as B, then C. B is moved in front of C: B stays, C follows it. -/
example : move 1 .before 2 [⟨1, 0, 0, 4⟩, ⟨2, 4, 0, 4⟩, ⟨3, 12, 0, 4⟩] =
    [⟨1, 0, 0, 4⟩, ⟨2, 4, 0, 4⟩, ⟨3, 8, 0, 4⟩] := by decide

/-- "B inside a long clip A, and C behind A": B covered no time of its own,
    so C stays when B is moved to the end. -/
example : move 1 .after 2 [⟨1, 0, 0, 8⟩, ⟨2, 2, 0, 2⟩, ⟨3, 8, 0, 4⟩] =
    [⟨1, 0, 0, 8⟩, ⟨3, 8, 0, 4⟩, ⟨2, 12, 0, 2⟩] := by decide

/-- "A, which B lies in, is moved to the end": A covered time of its own on
    both sides of B. B comes up by the part in front of it, C by both, and
    no gap is left. Measured only up to B's start, the hole was two ticks
    and C stayed four ticks behind B. -/
example : move 0 .after 2 [⟨1, 0, 0, 8⟩, ⟨2, 2, 0, 2⟩, ⟨3, 8, 0, 4⟩] =
    [⟨2, 0, 0, 2⟩, ⟨3, 2, 0, 4⟩, ⟨1, 6, 0, 8⟩] := by decide

/-! ### A clip moved onto a gap next to itself

"C is moved onto the gap behind itself" and "onto the gap in front of
itself" of the engine's tests, in half lengths of two ticks: A and B back to
back from tick 1, C behind a gap of four ticks, D behind one of three. -/

def gaps : Track := [⟨1, 1, 0, 2⟩, ⟨2, 3, 0, 2⟩, ⟨3, 9, 0, 2⟩, ⟨4, 14, 0, 2⟩]

/-- Onto the gap behind itself: C stays, D follows it, and the gap in front
    of C keeps its width. -/
example : move 2 .intoGap 3 gaps = [⟨1, 1, 0, 2⟩, ⟨2, 3, 0, 2⟩, ⟨3, 9, 0, 2⟩, ⟨4, 11, 0, 2⟩] := by
  decide

/-- Onto the gap in front of itself: C follows B, and the gap behind C keeps
    its width. -/
example : move 2 .intoGap 2 gaps = [⟨1, 1, 0, 2⟩, ⟨2, 3, 0, 2⟩, ⟨3, 5, 0, 2⟩, ⟨4, 10, 0, 2⟩] := by
  decide

/-- B follows A directly: there is no gap in front of it, and nothing moves. -/
example : move 1 .intoGap 1 gaps = gaps := by decide

/-- Pick-up and drop alone, as the engine had it at first: C goes to the
    start of the two gaps taken as one, and D follows it directly. Both gaps
    are gone, and C moved left for a drop made behind it. -/
example : place .intoGap ⟨3, 9, 0, 2⟩ 2 (pickUp 2 gaps) =
    [⟨1, 1, 0, 2⟩, ⟨2, 3, 0, 2⟩, ⟨3, 5, 0, 2⟩, ⟨4, 7, 0, 2⟩] := by decide

/-! ### Where a move with gaps departs from close-gap + Ripple

The pick-up closes the hole (the Ripple family), the drop uses up the gap it
is made next to (the Push family). With a gap at the drop site the two do
not cancel, and the clips behind the drop site come up to a clip length
earlier than they were. -/

/-- A clip of four ticks, a tick behind the clip in front and ten ticks in
    front of the next, is moved up to the clip in front. It moves one tick;
    the clip behind it moves four. -/
example : move 1 .after 0 [⟨1, 0, 0, 2⟩, ⟨2, 3, 0, 4⟩, ⟨3, 17, 0, 2⟩] =
    [⟨1, 0, 0, 2⟩, ⟨2, 2, 0, 4⟩, ⟨3, 13, 0, 2⟩] := by decide

/-- Close-gap + Ripple for the same move leaves the last clip where it is. -/
example : ripple ⟨2, 2, 0, 4⟩ (closeGap 2 [⟨1, 0, 0, 2⟩, ⟨2, 3, 0, 4⟩, ⟨3, 17, 0, 2⟩]) =
    [⟨1, 0, 0, 2⟩, ⟨2, 2, 0, 4⟩, ⟨3, 17, 0, 2⟩] := by decide

/-- A move and the move back do not restore the play list: the gap in front
    of B is gone. -/
theorem move_back_differs :
    move 1 .after 2 (move 2 .before 1 [⟨1, 0, 0, 2⟩, ⟨2, 4, 0, 2⟩, ⟨3, 6, 0, 2⟩]) ≠
      [⟨1, 0, 0, 2⟩, ⟨2, 4, 0, 2⟩, ⟨3, 6, 0, 2⟩] := by decide

example : move 1 .after 2 (move 2 .before 1 [⟨1, 0, 0, 2⟩, ⟨2, 4, 0, 2⟩, ⟨3, 6, 0, 2⟩]) =
    [⟨1, 0, 0, 2⟩, ⟨2, 2, 0, 2⟩, ⟨3, 4, 0, 2⟩] := by decide

end Timeline
