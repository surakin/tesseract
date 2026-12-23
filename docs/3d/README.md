# Tesseract 3D calls: what this is, in plain words

> **This is a crazy experiment.** It is a very early prototype, built to find out whether the idea is fun or even makes sense.
> It is **not finished, not polished and absolutely not ready for real use.** It lives on its own branch (`3d`), is not part
> of the normal app, and may change completely, break, or be thrown away.
>
> It is **off by default, twice**: normal builds of Tesseract do not contain it at all, and a build that does contain it still keeps
> it switched off until you tick "Enable 3D calls (very early prototype)" in Settings → Advanced → Experimental. A change applies
> from the next call.
>
> Please don't rely on it for anything that matters. Don't use it for an important call.

## The idea

A video call usually looks like a grid of faces. This experiment asks: what if a call were a *place* instead?

When you switch the call to "World", everyone in the call appears as a small robot standing in a shared outdoor scene: a meadow
with rolling hills, trees, and a sky that goes through day and night. Each robot has a screen where its face would be, and the
screen shows that person's camera (or their picture if the camera is off). You walk around with the keyboard, look around with the
mouse, jump, and walk up to the people you want to talk to. Think of a very small, very simple game world wrapped around a call.

It is optional. Nobody is pushed into it: a call always starts as an ordinary call, and you choose whether to enter the world.

## What happens to people who don't have it

Only people using this experimental version of Tesseract can see the 3D world. Everyone else (for example someone using Element X
or Element Call) is still in the same call. They see and hear everyone as usual and notice nothing different. They simply don't
appear as a robot, because their app has no 3D view to put them in.

## Worlds made by people

The meadow is built in. A chat room can also carry its **own world**: a package with 3D models and small programs that decide how
the world behaves. Someone can publish it to a room, and the others in the room download it when they open the 3D view.

Because a world can contain programs written by someone else, Tesseract **asks before running them**, unless the world is the
built-in one, you have already said you trust it, or it comes from a person you have personally verified. A world that is changed
during a call shows a banner asking you to reload.

## What works today (a little)

- Switching a call between the normal grid and the 3D world.
- Walking, turning, looking around, jumping; robots that bump into each other; a day and night cycle.
- Each person's video on their robot's screen.
- Publishing and downloading a room's world, with the "do you want to run this?" question.

## What doesn't, or hasn't been checked

- **It has only really been tried on Linux.** The 3D view itself was once tried on Windows and macOS, but the world-sharing part was
  not. Some Linux setups (a different desktop toolkit) have not been tried at all.
- **Sharing worlds has not been tested against a real chat server with a second person.** It works in the developer's tests, not yet
  in real life.
- **Two security questions are still open.** A world from a person you verified runs without asking, and a world's size is only
  checked after it has been downloaded, so a malicious world could waste your memory. Both are written down and neither is fixed.
  This is one of the main reasons not to treat it as safe.
- **Sound is not 3D yet.** You hear everyone at the same volume wherever they stand.
- **A custom world with no solid ground makes you fall forever.**
- **The picture quality setting has not been judged by eye yet.** It was chosen so moving robots don't leave smeared trails, but nobody
  has looked at it in a real call.
- **The translations of the new texts were written by a model** and have not been read by anyone who speaks those languages.
- It leans on a **separate 3D engine** that is itself still being built, and Tesseract currently pins one exact version of it.

## Why do it at all?

Mostly curiosity. Calls with many people and little to look at get tiring, and a place you can wander through might feel
different, or might not. The only way to find out is to build a rough version and try it. If it turns out to be a bad idea, that is a
fine result too.

## Want the technical details?

These documents are written for developers and are much more detailed:

- [3D-WRITING-A-WORLD.md](3D-WRITING-A-WORLD.md): how to make your own world (start here if you want to build one).
- [3D-PLAN.md](3D-PLAN.md): what is built, what isn't verified, what is open (the best place to start).
- [3D-CALL-ROOMS.md](3D-CALL-ROOMS.md): the design and the decisions behind it.
- [3D-WORLD-BUNDLES.md](3D-WORLD-BUNDLES.md): how a world is packaged, shared and approved, plus the open security notes.
- [3D-DATA-STREAMS.md](3D-DATA-STREAMS.md): how robot movements travel between people.
- [3D-MSC-DRAFT.md](3D-MSC-DRAFT.md): an early draft of how this could become a proper Matrix proposal.
