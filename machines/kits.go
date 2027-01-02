// Make the kit tables in README.md from machines/kits.toml.
// Run it in the top folder of LEMU:
//
//	go run machines/kits.go          check kits.toml, then write README.md
//	go run machines/kits.go -links   only ask the servers if each download is there
package main

import (
	"flag"
	"fmt"
	"net/http"
	"net/url"
	"os"
	"regexp"
	"sort"
	"strings"
	"sync"
	"time"
)

const (
	kitsFile   = "machines/kits.toml"
	readmeFile = "README.md"
)

var (
	needed    = []string{"system", "version", "machine"}
	optional  = []string{"run", "url", "by"}
	osarchive = []string{"osarchive.dmtr.ru", "files.42718.net"}

	keyLine = regexp.MustCompile(`^(\w+)\s*=\s*"([^"\\]*)"\s*(#.*)?$`)
	goodURL = regexp.MustCompile(`^https?://[^\s()]+$`)
)

type kit struct {
	line int
	val  map[string]string
}

func (k kit) name() string {
	return fmt.Sprintf("line %d: %s %s, %s", k.line, k.val["system"], k.val["version"], k.val["machine"])
}

func has(list []string, s string) bool {
	for _, v := range list {
		if v == s {
			return true
		}
	}
	return false
}

// parse reads the part of TOML that kits.toml uses: [[kit]], key = "text"
// and comments.
func parse(text string) (kits []kit, bad []string) {
	for i, line := range strings.Split(text, "\n") {
		line = strings.TrimSpace(line)
		if line == "" || line[0] == '#' {
			continue
		}
		if line == "[[kit]]" {
			kits = append(kits, kit{i + 1, map[string]string{}})
			continue
		}
		m := keyLine.FindStringSubmatch(line)
		switch {
		case m == nil:
			bad = append(bad, fmt.Sprintf(`line %d: not key = "text": %s`, i+1, line))
		case len(kits) == 0:
			bad = append(bad, fmt.Sprintf("line %d: no [[kit]] above it", i+1))
		case !has(needed, m[1]) && !has(optional, m[1]):
			bad = append(bad, fmt.Sprintf("line %d: unknown key %s", i+1, m[1]))
		case strings.TrimSpace(m[2]) == "":
			bad = append(bad, fmt.Sprintf("line %d: %s is empty", i+1, m[1]))
		case strings.ContainsAny(m[2], "[]|<>`"):
			bad = append(bad, fmt.Sprintf("line %d: %s has a character that breaks the table", i+1, m[1]))
		default:
			val := kits[len(kits)-1].val
			if _, twice := val[m[1]]; twice {
				bad = append(bad, fmt.Sprintf("line %d: %s is here twice", i+1, m[1]))
			}
			val[m[1]] = m[2]
		}
	}
	return kits, bad
}

func check(kits []kit) (bad []string) {
	seen := map[string]bool{}
	for _, k := range kits {
		add := func(s string) { bad = append(bad, k.name()+": "+s) }
		for _, key := range needed {
			if k.val[key] == "" {
				add("no " + key)
			}
		}
		id := k.val["system"] + "|" + k.val["version"] + "|" + k.val["machine"]
		if seen[id] {
			add("is here twice")
		}
		seen[id] = true

		run, link := k.val["run"], k.val["url"]
		if run == "" && link == "" {
			add("needs a url or a run")
		}
		if run != "" {
			if _, err := os.Stat("machines/" + run + "/run.sh"); err != nil {
				add("no file machines/" + run + "/run.sh")
			}
		}
		if link != "" {
			u, err := url.Parse(link)
			if err != nil || !goodURL.MatchString(link) {
				add("url must be http or https, with no spaces or ()")
			} else if !has(osarchive, u.Hostname()) && k.val["by"] == "" {
				add(`not on osarchive, so it needs by = "your name"`)
			}
		}
	}
	return bad
}

// table has one row for each system and machine. The rows are sorted by
// system; the rest keeps the order of kits.toml.
func table(kits []kit, title string, link func(kit) string) string {
	type row struct {
		system, machine string
		links           []string
	}
	var rows []*row
	find := map[[2]string]*row{}
	for _, k := range kits {
		id := [2]string{k.val["system"], k.val["machine"]}
		if find[id] == nil {
			find[id] = &row{system: id[0], machine: id[1]}
			rows = append(rows, find[id])
		}
		find[id].links = append(find[id].links, link(k))
	}
	sort.SliceStable(rows, func(a, b int) bool {
		return strings.ToLower(rows[a].system) < strings.ToLower(rows[b].system)
	})
	out := "| System | Machine | " + title + " |\n|---|---|---|\n"
	for _, r := range rows {
		out += fmt.Sprintf("| %s | %s | %s |\n", r.system, r.machine, strings.Join(r.links, ", "))
	}
	return out
}

func kitLink(k kit) string {
	s := fmt.Sprintf("[%s](%s)", k.val["version"], k.val["url"])
	if by := k.val["by"]; by != "" {
		s += " (by " + by + ")"
	}
	return s
}

func runLink(k kit) string {
	return fmt.Sprintf("[%s](machines/%s/run.sh)", k.val["version"], k.val["run"])
}

// put changes the text between the two marks of a table.
func put(text, name, table string) string {
	start := "<!-- " + name + ": made by machines/kits.go -->\n"
	end := "<!-- " + name + " end -->"
	head, rest, ok1 := strings.Cut(text, start)
	_, tail, ok2 := strings.Cut(rest, end)
	if !ok1 || !ok2 {
		fail("README.md: the " + name + " marks are not there")
	}
	return head + start + table + end + tail
}

func linkProblem(link string) string {
	client := http.Client{Timeout: 20 * time.Second}
	answer, err := client.Head(link)
	if err != nil {
		return err.Error()
	}
	answer.Body.Close()
	if answer.StatusCode != http.StatusOK {
		return answer.Status
	}
	if strings.HasPrefix(answer.Header.Get("Content-Type"), "text/html") {
		return "a web page, not a file"
	}
	return ""
}

func checkLinks(kits []kit) {
	why := make([]string, len(kits))
	slots := make(chan bool, 6)
	var wg sync.WaitGroup
	for i, k := range kits {
		wg.Add(1)
		go func() {
			defer wg.Done()
			slots <- true
			why[i] = linkProblem(k.val["url"])
			<-slots
		}()
	}
	wg.Wait()
	var dead []string
	for i, k := range kits {
		if why[i] != "" {
			dead = append(dead, k.val["url"]+": "+why[i])
		}
	}
	fmt.Printf("%d of %d links are good\n", len(kits)-len(dead), len(kits))
	if len(dead) > 0 {
		fail(dead...)
	}
}

func fail(lines ...string) {
	fmt.Fprintln(os.Stderr, strings.Join(lines, "\n"))
	os.Exit(1)
}

func must[T any](v T, err error) T {
	if err != nil {
		fail(err.Error())
	}
	return v
}

func main() {
	links := flag.Bool("links", false, "only ask the servers if each download is there")
	flag.Parse()

	kits, bad := parse(string(must(os.ReadFile(kitsFile))))
	if bad = append(bad, check(kits)...); len(bad) > 0 {
		fail(kitsFile + ":\n" + strings.Join(bad, "\n"))
	}
	var ready, wanted []kit
	for _, k := range kits {
		if k.val["url"] != "" {
			ready = append(ready, k)
		} else {
			wanted = append(wanted, k)
		}
	}
	if *links {
		checkLinks(ready)
		return
	}
	text := string(must(os.ReadFile(readmeFile)))
	text = put(text, "kits", table(ready, "Download", kitLink))
	text = put(text, "wanted", table(wanted, "How it starts", runLink))
	if err := os.WriteFile(readmeFile, []byte(text), 0o644); err != nil {
		fail(err.Error())
	}
	fmt.Printf("README.md: %d kits, %d without a link\n", len(ready), len(wanted))
}
