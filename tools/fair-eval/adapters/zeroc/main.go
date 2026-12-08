// SPDX-License-Identifier: AGPL-3.0-only
// Built into 0c's Go module (AGPL-3.0), so this file is under 0c's licence, not Project Key's.
// zc-eval: headless 0c (v0.2.17) driver for Project Key's corpus comparison. Built into 0c's module with
// go build -overlay (see build.ps1), because it needs 0c's internal packages; nothing in 0c's tree is changed.
//
// The engine is set up as cmd/0c-server sets it up on a fresh install (settings.Read of a missing file), the neural
// selection worker attached through eng.Rerank exactly as 0c-server does it, except that learning is off and the first
// worker is started synchronously (OpenSupervised instead of OpenSupervisedAsync) so no row runs before the model is up.
//
// stdin: one row per line, "keys" or "text_before<TAB>keys" (evaluate.py's projectkey format); keys are standard
// (Daqian) layout key characters, space = first tone. Each row gets a fresh session seeded with text_before as the
// confirmed text before the caret, types every key as a key request, then presses Enter.
// stdout: "ms,ms,...<TAB>committed text" per row (per-request latencies, Enter last).
package main

import (
	"bufio"
	"crypto/sha256"
	"errors"
	"flag"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"time"
	"unicode/utf8"

	"github.com/0c-biggo/0c-ime/core/decode"
	"github.com/0c-biggo/0c-ime/core/engine"
	"github.com/0c-biggo/0c-ime/core/layout"
	"github.com/0c-biggo/0c-ime/core/lexicon"
	"github.com/0c-biggo/0c-ime/core/proto"
	"github.com/0c-biggo/0c-ime/core/rerank"
	"github.com/0c-biggo/0c-ime/core/zhuyin"
	"github.com/0c-biggo/0c-ime/internal/datadir"
	"github.com/0c-biggo/0c-ime/internal/eval"
	"github.com/0c-biggo/0c-ime/internal/neural"
	"github.com/0c-biggo/0c-ime/internal/settings"
)

func main() {
	data := flag.String("data", "", "compiled dictionary (assets/data)")
	pkg := flag.String("package", "", "neural select package (models/select); empty = statistical engine only")
	python := flag.String("python", "python", "Python with numpy and onnxruntime")
	worker := flag.String("worker", "", "platforms/neural/runtime/sequence_runtime.py")
	threads := flag.Int("threads", neural.DefaultThreads(), "worker threads (0c-server default: logical CPUs, at most 8)")
	timeout := flag.Duration("timeout", 100*time.Millisecond, "per-call neural deadline (0c-server default and maximum 100ms)")
	settingsDir := flag.String("settings-dir", "", "empty directory: no settings file there gives 0c's fresh-install defaults")
	boost := flag.Bool("boost", true, "run this process and the worker at above-normal priority (scheduling only)")
	logRequests := flag.Int("log-requests", 0, "print the first N neural requests (context, reading, candidates, scores) to stderr")
	flag.Parse()

	eng, err := datadir.Open(*data)
	check(err)
	report, err := settings.Read(settings.Path(filepath.Join(*settingsDir, "user.json")))
	check(err)
	if report.State != settings.StateMissing {
		check(fmt.Errorf("expected no settings file, found %s (%s)", report.Path, report.State))
	}
	config := report.Settings
	if config.Selection != settings.Neural || !config.DocumentContext || config.Punctuation || config.KeyboardLayout != layout.NameStandard {
		check(errors.New("fresh-install defaults are not neural selection + document context + standard layout + no punctuation"))
	}
	// Same assignments as cmd/0c-server/main.go at v0.2.17 (OS integration, vocab file and Caps Lock left out).
	eng.DocumentContextOff = !config.DocumentContext
	eng.Fuzzy = config.FuzzyConfig()
	eng.InputStyle = config.ProfileRules()
	eng.MixedInput = config.MixedInput
	eng.Toneless = config.EffectiveToneless()
	eng.EnglishAutocomplete = config.EnglishAutocomplete
	eng.CandidateBeforeCursor = config.CandidateCursor == "before"
	eng.EmojiShortcut = config.EmojiShortcut
	eng.EmojiEqualsFirst = config.EmojiEqualsFirst
	eng.EscKeepComposition = !config.EscClear
	eng.SpaceInsertsSpace = !config.SpaceSelects
	eng.AdvanceAfterSelect = config.AdvanceAfterSelect
	eng.CtrlPunct = config.EffectiveCtrlPunctuation()
	eng.ShiftSymbolHalfwidth = config.ShiftSymbolHalfwidth
	eng.AllSymbolsHalfwidth = config.AllSymbolsHalfwidth
	eng.CJKLatinSpace = config.CJKLatinSpace
	eng.CJKDigitSpace = config.CJKDigitSpace
	eng.ZhuyinErrorHint = config.ZhuyinErrorHint
	eng.NoLearning = true // evaluation: learning off (0c's default is on); selection and neural ranking are unchanged by it
	eng.SelectionKeys = config.SelectionKeys
	eng.Preview02 = true
	eng.SharedMode = config.ModeMemory == settings.ModeShared
	eng.StartEnglish = config.StartsEnglish()
	eng.Layout, _ = layout.ByName(config.KeyboardLayout)

	var sup *neural.Supervisor
	if *pkg != "" {
		manifest, err := os.ReadFile(filepath.Join(*data, "manifest.json"))
		check(err)
		sup, err = neural.OpenSupervised(neural.Config{Python: *python, Script: *worker, Package: *pkg,
			DictionarySHA256: fmt.Sprintf("%x", sha256.Sum256(manifest)), Threads: *threads, Timeout: *timeout})
		check(err)
		sup.SetLog(func(f string, a ...any) { fmt.Fprintf(os.Stderr, "neural: "+f+"\n", a...) })
		// Desktop crash-loop guards (3 s cooldown, 30 restarts an hour), loosened so rows retyped after a deadline missed
		// under this machine's load do not stall; restarts never change what the model answers.
		sup.Cooldown, sup.MaxPerHour = 500*time.Millisecond, 1<<30
		if *boost {
			fmt.Fprintf(os.Stderr, "above-normal priority for %d processes\n", raisePriority())
		}
		eng.Rerank = sup.Options()
		if *logRequests > 0 {
			eng.Rerank.Scorer = &loggingScorer{inner: eng.Rerank.Scorer, left: *logRequests}
		}
		o := eng.Rerank
		fmt.Fprintf(os.Stderr, "neural on: weight %g margin %g contextless %g short-contextless %g (<=%d syllables) context %d runes, threads %d, timeout %v\n",
			o.Weight, o.Margin, o.ContextlessWeight, o.ShortContextlessWeight, o.ShortContextlessSyllables, o.ContextRunes, *threads, *timeout)
	} else {
		fmt.Fprintln(os.Stderr, "neural off: statistical engine only")
	}

	lex, ok := eng.Model.Lex.(*lexicon.Compact)
	if !ok {
		check(errors.New("compiled dictionary expected"))
	}
	reader := eval.NewReader(lex, eng.Model.LM)
	gen := eng.Model.Gen
	out := bufio.NewWriter(os.Stdout)
	defer out.Flush()
	in := bufio.NewScanner(os.Stdin)
	in.Buffer(make([]byte, 1<<16), 1<<20)
	var rows, bells, early, leftover, retried, fellBack, pokes int
	var total time.Duration
	// missed counts the neural calls that did not get a model answer for load reasons (deadline, dead or restarting
	// worker); the statistical order stood in for them. Model-side "unsupported input" fallbacks are not counted.
	missed := func() int {
		if sup == nil {
			return 0
		}
		st := sup.Stats()
		return st.Timeouts + st.Errors + st.Unavailable
	}
	for in.Scan() {
		line := in.Text()
		before, keys, found := strings.Cut(line, "\t")
		if !found {
			before, keys = "", line
		}
		var lat []string
		var text string
		// This machine runs other heavy jobs; a row where any call missed the 100 ms deadline is typed again once
		// the worker is back, so the score reflects 0c's ranking rather than this machine's load.
		for attempt := 1; ; attempt++ {
			m0 := missed()
			lat, text = typeRow(eng, reader, before, keys, &total, &bells, &early, &leftover)
			if missed() == m0 {
				break
			}
			if attempt == 5 {
				fellBack++
				break
			}
			if attempt == 1 {
				retried++
			}
			// 0c restarts a dead worker from the next Score call after a 3 s cooldown (the next keystroke on the
			// desktop); poke it the same way until it is ready. These pokes are subtracted from "unavailable" below.
			for deadline := time.Now().Add(2 * time.Minute); sup.State() != "ready" && time.Now().Before(deadline); {
				time.Sleep(500 * time.Millisecond)
				if sup.State() != "ready" {
					sup.Score(rerank.Request{})
					pokes++
				}
			}
			if *boost {
				raisePriority() // the restarted worker is a new process
			}
		}
		if eng.Model.Gen != gen {
			check(errors.New("personal model changed: learning was not off"))
		}
		rows++
		fmt.Fprintf(out, "%s\t%s\n", strings.Join(lat, ","), text)
	}
	check(in.Err())
	out.Flush()
	fmt.Fprintf(os.Stderr, "rows %d, key requests %.3f s total, bells %d, early commits %d, composition left after Enter %d, rows retyped after a missed neural deadline %d, rows still missing one after 5 tries %d\n",
		rows, total.Seconds(), bells, early, leftover, retried, fellBack)
	if sup != nil {
		st := sup.Stats()
		fmt.Fprintf(os.Stderr, "neural stats: calls %d scored %d timeouts %d errors %d unavailable %d restarts %d mean %.2f ms/call\n",
			st.Calls-pokes, st.Scored, st.Timeouts, st.Errors, st.Unavailable-pokes, sup.Restarts(), float64(st.TotalUS)/1000/float64(max(1, st.Scored)))
		sup.Close()
	}
}

// typeRow types one row in a fresh session (text_before seeded as confirmed context), then Enter.
func typeRow(eng *engine.Engine, reader eval.Reader, before, keys string, total *time.Duration, bells, early, leftover *int) ([]string, string) {
	id := eng.OpenSession()
	defer eng.CloseSession(id)
	eng.Session(id).SeedDocumentContextForEval(before, lastWord(reader, before))
	var committed strings.Builder
	var lat []string
	press := func(k string) proto.Snapshot {
		t := time.Now()
		snap, err := eng.Do(id, proto.Request{Type: proto.Key, Key: k})
		check(err)
		d := time.Since(t)
		*total += d
		lat = append(lat, fmt.Sprintf("%.3f", float64(d.Microseconds())/1000))
		if snap.Bell {
			*bells++
		}
		committed.WriteString(snap.Commit)
		return snap
	}
	for _, k := range keys {
		if press(string(k)).Commit != "" {
			*early++ // a commit before Enter would mean the keys were not read as one composition
		}
	}
	if snap := press(proto.KeyEnter); len(snap.Preedit) > 0 {
		*leftover++
	}
	return lat, committed.String()
}

// lastWord is the statistical context word 0c keeps after committing text: the last complete word of the trailing Han
// run, "" when the text ends in anything else (committedTail returns "" for a literal such as punctuation).
// shortcut: 0c takes the last word of the path it decoded from the user's keys; here the dictionary segmentation 0c's
// own evaluator uses (eval.Reader.Segment) stands in for it, since only the text is known.
func lastWord(r eval.Reader, text string) string {
	rs := []rune(text)
	end := len(rs)
	start := end
	for start > 0 && zhuyin.IsHan(rs[start-1]) {
		start--
	}
	if start == end {
		return ""
	}
	_, words, ok := r.Segment(string(rs[start:end]))
	if !ok || len(words) == 0 || utf8.RuneCountInString(words[len(words)-1]) > decode.MaxWordLen {
		return ""
	}
	return words[len(words)-1]
}

// loggingScorer shows what the session sends the worker (debug only; scores pass through unchanged).
type loggingScorer struct {
	inner rerank.Scorer
	left  int
}

func (l *loggingScorer) Score(r rerank.Request) ([]float64, error) {
	scores, err := l.inner.Score(r)
	if l.left > 0 {
		l.left--
		var cands []string
		for i, c := range r.Candidates {
			s := "?"
			if i < len(scores) {
				s = fmt.Sprintf("%.2f", scores[i])
			}
			cands = append(cands, fmt.Sprintf("%s(%.2f|%s)", c.Text, c.LogScore, s))
		}
		fmt.Fprintf(os.Stderr, "neural request: context %q mode %q reading %v -> %s err %v\n", r.Context, r.Mode, r.Reading, strings.Join(cands, " "), err)
	}
	return scores, err
}

func check(err error) {
	if err != nil {
		fmt.Fprintln(os.Stderr, "zc-eval:", err)
		os.Exit(1)
	}
}
