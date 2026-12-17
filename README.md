# blametrace

[![CI](https://github.com/AurumCarlos/blametrace/actions/workflows/ci.yml/badge.svg)](https://github.com/AurumCarlos/blametrace/actions/workflows/ci.yml)

**Un `git blame` des actions d'un programme.**

`blametrace` lance un programme sous `ptrace` et intercepte ses appels
système importants : ouverture de fichiers, connexions réseau et
lancements de programmes. Pour chacun, il remonte la pile d'appels avec
libdwfl et retient la première frame qui appartient à votre dépôt git. Il
fait ensuite un `git blame` de cette ligne. On obtient, pour chaque
action du programme, la ligne de code responsable et le dernier commit
qui a modifié cette ligne.

```
$ blametrace run -- ./toy
openat("toy.conf", O_RDONLY) = 3  <- config.c:10 load_config()  <- 7f7897e "load config file" (Bob, 2024-03-02)
connect(127.0.0.1:40697) = 0  <- net.c:23 send_metrics()  <- be2a798 "add telemetry" (Carol, 2024-06-15)
```

La démo de [`demo/demo.sh`](demo/demo.sh) enchaîne `run`, `diff` et
`bisect` sur un petit dépôt recréé à chaque fois. Son enregistrement se
rejoue avec `asciinema play demo/demo.cast`.

Deux modes s'appuient sur ces traces :

- **`diff`** compare le *comportement* de deux exécutions (par exemple
  avant et après un changement) et indique, pour chaque action nouvelle,
  la ligne responsable et son blame ;
- **`bisect`** trouve le commit qui a introduit un comportement (« depuis
  quand ce programme se connecte-t-il à ce serveur ? ») en pilotant
  `git bisect run` dans un worktree temporaire.

Plateforme : Linux x86-64. Langage : C11. Seule dépendance : elfutils.

---

## Installation

Sous Arch Linux :

```sh
pacman -S elfutils            # libdw / libdwfl (seule dépendance)
pacman -S --needed base-devel git   # gcc, make, pkg-config, git
make                          # produit build/blametrace
```

Le binaire est autonome. Copiez `build/blametrace` dans un répertoire du
`PATH`.

Tests :

```sh
make check      # tests unitaires + tests d'intégration
make asan       # idem, recompilé avec -fsanitize=address,undefined
make valgrind   # idem, blametrace sous valgrind (fuites, erreurs mémoire)
```

Les tests n'accèdent jamais à Internet : le test réseau se connecte à un
petit serveur lancé sur 127.0.0.1. Il faut `valgrind` pour la dernière
cible.

**ptrace.** Avec `kernel.yama.ptrace_scope` à 0 ou 1 (la valeur par
défaut d'Arch), un processus peut tracer ses descendants, ce qui suffit à
`blametrace`. Avec 2 ou 3, le traçage est réservé à root, ou impossible.

**Informations de débogage.** Pour qu'une action soit attribuée, le code
de votre dépôt doit être compilé avec `-g`. Les bibliothèques système
n'ont pas besoin de symboles : leurs frames sont seulement traversées.

---

## Utilisation

Tous les exemples ci-dessous sont des sorties réelles, obtenues sur le
dépôt jouet des tests (`sh tests/fixtures/make_repo.sh /tmp/demo/toy`).
Ce dépôt contient sept commits de cinq auteurs. Le programme `toy` lit un
fichier de configuration, envoie des métriques sur 127.0.0.1, lance un
programme d'aide dans un processus fils et écrit un fichier d'état depuis
un thread.

### `run` : tracer et attribuer

```
blametrace run [options] -- programme [args...]
```

```
$ cd /tmp/demo/toy && make
$ blametrace run -- ./toy
execve("./toy", ["./toy"]) = 0  <- <no frame in repo>
openat("/etc/ld.so.cache", O_RDONLY|O_CLOEXEC) = 3  <- <no frame in repo>
openat("/usr/lib/libc.so.6", O_RDONLY|O_CLOEXEC) = 3  <- <no frame in repo>
openat("toy.conf", O_RDONLY) = 3  <- config.c:10 load_config()  <- 7f7897e "load config file" (Bob, 2024-03-02)
connect(127.0.0.1:40697) = 0  <- net.c:23 send_metrics()  <- be2a798 "add telemetry" (Carol, 2024-06-15)
[pid 28410] execve("/bin/true", ["true", "--from-toy"]) = 0  <- helper.c:11 run_helper()  <- 6008d6e "run helper in child" (Erin, 2024-09-01)
[pid 28410] openat("/etc/ld.so.cache", O_RDONLY|O_CLOEXEC) = 3  <- <no frame in repo>
[pid 28410] openat("/usr/lib/libc.so.6", O_RDONLY|O_CLOEXEC) = 3  <- <no frame in repo>
[pid 28410] openat("/usr/lib/locale/locale-archive", O_RDONLY|O_CLOEXEC) = -1 ENOENT  <- <no frame in repo>
[pid 28410] openat("/usr/share/locale/locale.alias", O_RDONLY|O_CLOEXEC) = 3  <- <no frame in repo>
[pid 28410] openat("/usr/lib/locale/en_US.UTF-8/LC_IDENTIFICATION", O_RDONLY|O_CLOEXEC) = -1 ENOENT  <- <no frame in repo>
...
[tid 28412] openat("toy.state", O_WRONLY|O_CREAT|O_TRUNC, 0644) = 3  <- worker.c:12 worker_main()  <- ff728b1 "background worker" (Frank, 2025-01-20)
toy: done
```

Chaque ligne se lit ainsi : l'appel décodé, son résultat (avec le nom de
l'errno en cas d'échec), la première frame du dépôt (`fichier:ligne
fonction()`), puis le commit, son résumé, l'auteur et la date. Le préfixe
`[pid N]` désigne un autre processus que le premier. Ici, c'est le fils
qui exécute `/bin/true`, dont toutes les actions viennent de la libc.
Le préfixe `[tid N]` désigne un autre thread.
`<no frame in repo>` signifie qu'aucune frame de la pile ne vient du
dépôt : chargeur dynamique, libc, ou programme externe.

Le code de sortie de `blametrace run` est celui du programme tracé, ou
128+N s'il a été tué par le signal N. Les erreurs d'utilisation donnent
2, et les erreurs internes 255.

| option | effet |
|---|---|
| `--repo DIR` | dépôt auquel attribuer (défaut : celui du répertoire courant) |
| `--rev REV` | révision à blâmer (défaut : `HEAD`) |
| `--no-blame` | tracer sans attribuer |
| `--stack` | afficher toute la pile symbolisée de chaque appel |
| `--depth N` | profondeur maximale de pile (défaut : 64) |
| `--extra` | tracer aussi `unlink*` et `rename*` |
| `--no-seccomp` | arrêter le programme à chaque appel système au lieu de filtrer avec seccomp-BPF (plus lent, sans `no_new_privs`) |
| `--json` | sortie JSON Lines |
| `-o FICHIER` | écrire la trace dans un fichier |
| `--color auto\|always\|never` | couleurs (défaut : seulement vers un terminal ; `NO_COLOR` est respecté) |
| `--debuginfod` | autoriser elfutils à télécharger des symboles (désactivé par défaut) |

**Pile complète**, avec `--stack` :

```
connect(127.0.0.1:57033) = 0  <- net.c:23 send_metrics()  <- be2a798 "add telemetry" (Carol, 2024-06-15)
    #0  0x00007b4db3322cd0 connect (libc.so.6)
    #1  0x0000622de58c24b0 send_metrics at /tmp/demo/toy/net.c:23
    #2  0x0000622de58c23b4 main at /tmp/demo/toy/main.c:22
    #3  0x00007b4db3227781 ?? (libc.so.6)
    #4  0x00007b4db32278b9 __libc_start_main (libc.so.6)
    #5  0x0000622de58c2195 _start (toy)
```

La frame #0 est dans la libc, donc la frame retenue est la #1, la
première qui vient du dépôt.

**Arbre de travail modifié.** Le blame porte sur le contenu actuel des
fichiers (`git blame --contents`) : une ligne modifiée et non commitée
est signalée comme telle, et les lignes déplacées restent attribuées à
leur commit d'origine.

```
$ sed -i 's/toy.conf/toy.ini/' config.c && make
$ blametrace run -- ./toy
blametrace: warning: the work tree of /tmp/demo/toy differs from ff728b1: modified lines are reported as "Not Committed Yet"
openat("toy.ini", O_RDONLY) = -1 ENOENT  <- config.c:10 load_config()  <- Not Committed Yet
```

**Binaire strippé.** Le programme est tracé quand même, mais ses frames
ne peuvent pas être attribuées :

```
blametrace: warning: /tmp/demo/toy-stripped has no debug information (stripped?): its frames cannot be attributed
```

### Sortie JSON

`--json` écrit un objet par ligne : un enregistrement `meta` au début,
un `event` par appel système, et un `exit` à la fin. Exemple (la pile est
abrégée ici) :

```json
{"type":"meta","format":1,"argv":["./toy"],"repo":"/tmp/demo/toy","commit":"ff728b1c391db99953b61a32bdfda776d5a8d555","dirty":false,"start":"2026-12-17T22:57:16.132624Z"}
{"type":"event","seq":5,"time":"2026-12-17T22:57:16.141282Z","pid":28162,"tid":28162,"syscall":"connect","call":"connect(127.0.0.1:57033)","signature":"connect(127.0.0.1:57033)","args":[{"name":"sockfd","type":"fd","value":3},{"name":"addr","type":"sockaddr","value":{"family":"AF_INET","address":"127.0.0.1","port":57033}},{"name":"addrlen","type":"int","value":16}],"ret":0,"errno":null,"flags":[],"stack":[{"pc":"0x7f7acbd22cd0","module":"/usr/lib/libc.so.6","function":"connect","file":null,"line":null},{"pc":"0x64c8cc6174b0","module":"/tmp/demo/toy/toy","function":"send_metrics","file":"/tmp/demo/toy/net.c","line":23}, ...],"frame":1,"location":{"file":"net.c","line":23,"function":"send_metrics"},"blame":{"commit":"be2a798a51051e3cbee5c9cf521a2da9b14712bb","uncommitted":false,"boundary":false,"author":"Carol","author_mail":"<carol@example.com>","author_time":1718442000,"author_tz":"+0200","date":"2024-06-15","summary":"add telemetry","orig_file":"net.c","orig_line":23}}
{"type":"exit","status":0}
```

Un chemin qui n'est pas en UTF-8 garde ses octets : un octet invalide
`XX` est écrit `\udcXX` (« surrogateescape »). Le format complet est
décrit dans [docs/DESIGN.md](docs/DESIGN.md#sortie-json-lines).

### `diff` : ce qui a changé dans le comportement

```
blametrace diff [options] A.jsonl B.jsonl
```

Avant le commit « add telemetry » (tag `fixbuild`) et sur `main` :

```
$ git checkout fixbuild && make && blametrace run --json -o old.jsonl -- ./toy
$ git checkout main     && make && blametrace run --json -o new.jsonl -- ./toy
$ blametrace diff old.jsonl new.jsonl
+ connect(127.0.0.1:<eport>) = ok  <- net.c:23 send_metrics()  <- be2a798 "add telemetry" (Carol, 2024-06-15)
+ execve("/bin/true", ["true", "--from-toy"]) = ok  <- helper.c:11 run_helper()  <- 6008d6e "run helper in child" (Erin, 2024-09-01)
+ openat("/usr/lib/locale/locale-archive", O_RDONLY|O_CLOEXEC) = ENOENT  <- <no frame in repo>
+ openat("/usr/share/locale/locale.alias", O_RDONLY|O_CLOEXEC) = ok  <- <no frame in repo>
+ openat("/usr/lib/locale/en_US.UTF-8/LC_IDENTIFICATION", O_RDONLY|O_CLOEXEC) = ENOENT  <- <no frame in repo>
...
+ openat("toy.state", O_WRONLY|O_CREAT|O_TRUNC, 0644) = ok  <- worker.c:12 worker_main()  <- ff728b1 "background worker" (Frank, 2025-01-20)
11 added, 0 removed
```

Trois comportements sont nouveaux : la connexion, le lancement de
`/bin/true` et le fichier d'état. Chacun est attribué au commit de sa
ligne, d'après le blame de la trace B. Ce commit n'est pas toujours celui
qui a introduit le comportement : pour cela, utilisez `bisect` (voir
[l'exemple de curl](#real-world-example)). Les lignes `locale` viennent
de `/bin/true` lui-même, d'où `<no frame in repo>`. Entre `fixbuild` et
`telemetry`, la seule différence est le `connect` (c'est vérifié par le
test `t_diff.sh`).

Les deux exécutions ont utilisé des ports différents, mais le `connect`
n'apparaît qu'une fois : il est **normalisé**. Chaque événement est
réduit à une clé, faite de sa signature normalisée et de son résultat
(`ok`, le nom de l'errno, ou `?`). Une différence de clé est une
différence de comportement. L'ordre des événements et leur nombre
d'occurrences n'en sont pas.

| normalisation par défaut | exemple |
|---|---|
| descripteurs de fichiers (autres que `AT_FDCWD`) | `openat(<fd>, "x", O_RDONLY)` |
| PID dans `/proc` | `/proc/1234/status` → `/proc/<pid>/status` |
| noms dans `/tmp`, `/var/tmp` | `/tmp/tmp.Ab12Cd/x` → `/tmp/<tmp>/x` |
| ports éphémères (32768–65535) dans `connect` | `127.0.0.1:47523` → `127.0.0.1:<eport>` |

| option | effet |
|---|---|
| `--rule 'REGEX=>REMPL'` | règle supplémentaire (ERE POSIX, `\1`..`\9`), répétable |
| `--rules FICHIER` | une règle par ligne, `#` pour les commentaires |
| `--no-default-rules` | désactiver les règles par défaut |
| `--ignore-result` | ne comparer que les appels, pas leur succès ou leur échec |
| `--json` | une ligne JSON par différence |

Code de sortie : 0 si les comportements sont identiques, 1 s'il y a des
différences, 2 en cas d'erreur. Le résumé est écrit sur stderr.

### `bisect` : depuis quand ?

```
blametrace bisect --good REV --bad REV --match ERE [--build CMD] [options] -- programme [args...]
```

```
$ blametrace bisect --good skeleton --bad main --build make --match '^connect\(' -- ./toy
bisect: checking --bad main and --good skeleton
bisect: ff728b1 present: connect(127.0.0.1:<eport>) = ok
bisect: 4fe68a4 absent
bisect: 997b69f absent
bisect: 6008d6e present: connect(127.0.0.1:<eport>) = ok
bisect: be2a798 present: connect(127.0.0.1:<eport>) = ok
first bad commit: be2a798a51051e3cbee5c9cf521a2da9b14712bb
    add telemetry
    Carol <carol@example.com>, 2024-06-15
behaviour: connect(127.0.0.1:57033)
    <- net.c:23 send_metrics()  <- be2a798 "add telemetry" (Carol, 2024-06-15)
```

`--match` est une regex POSIX étendue, appliquée à la clé de `diff`, par
exemple `connect(127.0.0.1:<eport>) = ok`. Une regex sur la clé peut
donc aussi viser un échec : `'^openat\("toy\.conf".* = ENOENT$'`.

Fonctionnement :

1. `git worktree add` dans un répertoire temporaire. Votre checkout, votre
   HEAD et vos fichiers non commités ne sont jamais touchés.
2. Vérification des bornes : le comportement doit apparaître à `--bad` et
   pas à `--good`. Sinon le code de sortie est 1, avec un message clair.
3. `git bisect run blametrace __bisect-step CONFIG`. Pour chaque commit,
   le prédicat lance `sh -c "$BUILD"` dans le worktree (un échec renvoie
   **125**, et git saute le commit), puis trace le programme et cherche
   la regex. Il renvoie 1 si le comportement est présent, 0 s'il est
   absent.
4. Le worktree et le répertoire temporaire sont **toujours** supprimés, y
   compris sur Ctrl-C ou SIGTERM. Les processus lancés (git, build,
   programme tracé) sont arrêtés avant.

Le programme est lancé depuis le répertoire du worktree qui correspond au
répertoire courant. Code de sortie : 0 si le commit est trouvé, 1 sans
réponse (bornes fausses, ou seulement des commits impossibles à
compiler), 2 pour une erreur d'utilisation.

---

## Real-world example

curl, compilé depuis son dépôt officiel (HTTP seulement, sans TLS,
`-g -fno-omit-frame-pointer`), interroge un serveur local. Extrait de la
trace de **curl 8.24.0**, sans les bibliothèques ni les locales (les chemins
des commandes sont abrégés) :

```
$ blametrace run --repo ~/curl -- ./curl -s -o /tmp/out http://127.0.0.1:36293/
openat("/root/rw/home/.curlrc", O_RDONLY) = -1 ENOENT  <- src/tool_findfile.c:74 checkhome()  <- 9678ff5 "build: avoid overriding system `open` and `stat` symbols" (Viktor Szakats, 2025-09-30)
openat("/etc/passwd", O_RDONLY|O_CLOEXEC) = 3  <- src/tool_findfile.c:141 findfile()  <- 2be1aa6 "tool_findfile: search for a file in the homedir" (Daniel Stenberg, 2021-11-19)
connect(127.0.0.1:36293) = -1 EINPROGRESS  <- lib/cf-socket.c:1477 do_connect()  <- aa1a153 "lib: fix unity builds with BearSSL, MSH3, Quiche, OmniOS" (Viktor Szakats, 2024-09-06)
openat("/tmp/out", O_WRONLY|O_CREAT|O_TRUNC, 0666) = 7  <- src/tool_cb_wrt.c:88 tool_create_output_file()  <- 20142f5 "build: avoid overriding system symbols for fopen functions" (Viktor Szakats, 2025-09-14)
```

Entre **curl 7.81.0 et 7.82.0**, une seule différence de comportement :
curl cherche un fichier de configuration de plus.

```
$ blametrace diff 7_81_0.jsonl 7_82_0.jsonl
+ openat("/root/rw/home/.config/curlrc", O_RDONLY) = ENOENT  <- src/tool_findfile.c:77 checkhome()  <- 2be1aa6 "tool_findfile: search for a file in the homedir" (Daniel Stenberg, 2021-11-19)
1 added, 0 removed
$ blametrace bisect --good curl-7_81_0 --bad curl-7_82_0 --build "sh build.sh" \
    --match '^openat\(.*/\.config/' -- ./bld/src/curl -s -o /tmp/out http://127.0.0.1:36293/
...
first bad commit: 764e4f066d5719e68fa0d6b0b0d9efa0625c5c15
    tool_findfile: check ~/.config/curlrc too
...
```

Les deux réponses sont différentes, et c'est normal. Le blame désigne le
dernier commit qui a touché la ligne de l'`open()`. Cette ligne n'a pas
changé : c'est la liste des chemins à essayer qui s'est allongée. `bisect`
trouve le commit qui a vraiment introduit le comportement (ici en
1 min 52 s, avec dix compilations de curl).

---

## Performances

`blametrace` installe un filtre seccomp-BPF dans le programme tracé : le
noyau ne l'arrête que sur les appels suivis, et le reste s'exécute à
vitesse normale. `--no-seccomp` garde l'ancien mode, qui arrête le
programme à l'entrée et à la sortie de chaque appel système. Les deux
modes produisent la même trace (vérifié par `t_seccomp.sh`).

Mesure avec `make bench` : 200 000 `read` de 16 octets, 200 000 `getpid`
et 100 `openat`, dont seuls les `openat` sont suivis.

| mode | médiane de 7 exécutions | par rapport au natif |
|---|---|---|
| sans traçage | 35,9 ms | ×1,0 |
| `--no-seccomp` | 21 585,6 ms | ×602 |
| seccomp-BPF (défaut) | 56,0 ms | ×1,6 |

Conditions : i7-12650H, Arch Linux sous **WSL2** (noyau 6.6.87.2), avec
`--no-blame`. Ce programme est un cas extrême, car il ne fait que des
appels système. Le coût d'un arrêt ptrace dépend aussi beaucoup de la
machine : les rapports seront différents sur un Linux natif.

---

## Architecture

```
run:     programme
           -> tracer        ptrace : entrées/sorties des syscalls, threads, fork, exec
           -> syscalls      table des appels suivis + decode (mémoire du processus tracé)
           -> unwind        pile d'appels avec libdwfl
           -> symbolize     adresse -> fonction, fichier:ligne (DWARF, cache)
           -> attrib        première frame dont le fichier est dans le dépôt
           -> blame         git blame --porcelain (fork/execvp, cache)
           -> output        texte ou JSON Lines

diff:    A.jsonl, B.jsonl -> json -> normalize -> ensembles de clés -> +/- (blame de B)

bisect:  worktree temporaire -> git bisect run -> blametrace __bisect-step
                                                  (build, run --json, --match)
```

Un `.h` par module dans `include/`, l'implémentation dans `src/` :

| module | rôle |
|---|---|
| `tracer` | boucle `ptrace` : fork/TRACEME/exec, options, entrées/sorties de syscalls via `PTRACE_GET_SYSCALL_INFO`, threads, fork/vfork/clone, exec, signaux |
| `syscalls` | table des appels suivis (open, openat, connect, execve, execveat ; avec `--extra` : unlink*, rename*) et description de leurs arguments |
| `seccomp` | filtre seccomp-BPF généré à partir de la table de `syscalls`, pour ne s'arrêter que sur les appels suivis |
| `decode` | lecture de la mémoire du processus tracé (`process_vm_readv`) : chaînes, argv, `sockaddr` IPv4/IPv6/unix, flags d'`open`, noms d'errno |
| `event` | événement (arguments, retour, pile, blame), formes texte et normalisée |
| `unwind` | une session libdwfl par processus (`dwfl_linux_proc_attach`), modules rechargés après un exec ou un dlopen |
| `symbolize` | adresse → fonction, fichier, ligne ; cache par (build-id, adresse) ; chemins canoniques |
| `attrib` | choix de la première frame dont le fichier source est dans le dépôt |
| `blame` | `git blame --porcelain -L n,n --contents`, parseur porcelain, cache, détection d'un arbre modifié |
| `proc` | exécution de `git` sans shell : `fork`/`execvp`, pipes, `poll`, groupes de processus |
| `output` | rendu texte (couleurs, `--stack`) et JSON Lines |
| `json` | écriture et lecture JSON (surrogateescape pour les octets non UTF-8) |
| `normalize` | règles `REGEX=>REMPL` en ERE POSIX |
| `diff` | clés de comportement et comparaison de deux traces |
| `bisect` | worktree, prédicat, vérification des bornes, nettoyage garanti |
| `cli`, `main` | options et sous-commandes |
| `common`, `strmap` | erreurs, allocation, chaînes dynamiques, table de hachage |

Les choix techniques, les options écartées et leurs raisons sont dans
[docs/DESIGN.md](docs/DESIGN.md).

**Sécurité.** `blametrace` ne passe jamais par un shell pour ses propres
commandes : `git` est lancé avec `fork` et `execvp`, et les arguments
sont passés tels quels. Les révisions sont vérifiées avec
`rev-parse --verify --end-of-options`, ce qui empêche une révision de
ressembler à une option. La seule exception est `bisect --build`, qui est
par définition une ligne de commande écrite par l'utilisateur, exécutée
avec `sh -c`.

**Tests.**

- `tests/unit/` : décodage des arguments et des `sockaddr`, lecture
  mémoire, normalisation, parseur porcelain, dates, JSON, table de
  hachage et chemins canoniques des symboles.
- `tests/integration/` : traçage, déroulement de pile (PIE, non-PIE,
  threads, strippé, liens symboliques), attribution et blame (arbre
  modifié, autre révision, autre dépôt), JSON, diff, bisect
  (interruption comprise).
- Tous les tests passent sous `make check`, `make asan` et
  `make valgrind`.

---

## Limites connues

- **x86-64 uniquement.** Les appels 32 bits (`int 0x80`) et x32 sont
  ignorés, avec un avertissement.
- **Informations de débogage nécessaires.** Un binaire strippé est tracé,
  mais ses frames ne peuvent pas être attribuées : un avertissement le
  signale. Avec `-O2`, une fonction intégrée (inlinée) est attribuée à la
  ligne de son corps, mais le nom affiché est celui de la fonction qui
  l'appelle. Une frame peut manquer après une optimisation d'appel
  terminal (tail call).
- **Langages compilés seulement.** Pour Python, Node, la JVM, etc., la
  pile native montre l'interpréteur et pas votre code.
- **Appels suivis.** Seuls `open`, `openat`, `connect`, `execve` et
  `execveat` sont suivis, plus `unlink*` et `rename*` avec `--extra`.
  `openat2`, `sendto`, `bind`, `accept`, etc. ne le sont pas.
- **io_uring.** Les E/S soumises par un anneau io_uring (ouvertures et
  connexions comprises) échappent à `ptrace`. blametrace le signale une
  fois par processus, dès le premier `io_uring_setup` : un avertissement
  sur stderr, et un enregistrement `"type":"warning"` en JSON.
- **Heuristique d'attribution.** C'est la frame du dépôt la plus proche
  de l'appel qui est blâmée. Si votre code passe par un *wrapper* interne
  (par exemple `xopen()`), toutes les ouvertures sont attribuées au
  wrapper. Pour l'instant, aucune option ne permet de l'ignorer.
- **Coût.** Par défaut, un filtre seccomp-BPF n'arrête le programme que
  sur les appels suivis (voir [Performances](#performances)). Chaque appel
  suivi coûte encore deux arrêts et un déroulement de pile.
- **ptrace.** Un programme déjà tracé, ou qui utilise lui-même `ptrace`
  (débogueurs, sandboxes), ne peut pas être tracé. Le filtre seccomp
  impose `no_new_privs` : les exécutables setuid (`sudo`, `ping`…)
  n'obtiennent pas leurs privilèges, même si blametrace est lancé par
  root (sauf avec `--no-seccomp`). Sans `PTRACE_SEIZE`, un `SIGSTOP` ou un
  Ctrl-Z envoyé au programme tracé ne le suspend pas vraiment (voir
  DESIGN.md).
- **Conteneurs.** Si un filtre seccomp déjà en place (profil Docker par
  défaut, par exemple) refuse un appel, cette tentative n'apparaît pas
  dans la trace. Elle y est avec `--no-seccomp`.
- **Blame et origine.** Le blame donne le dernier commit qui a modifié la
  ligne. Après un renommage ou un changement de style, ce n'est pas celui
  qui a introduit le comportement ; `bisect` répond à cette question.
- **Blame.** Le blame porte sur la révision enregistrée (`HEAD` ou
  `--rev`) et sur le contenu actuel des fichiers. Un code généré hors du
  dépôt, ou compilé depuis un autre répertoire, n'est pas attribué. Les
  sous-modules ne sont pas gérés : le blame est fait dans le dépôt
  principal, qui ne connaît pas leur contenu ligne par ligne.
- **diff.** La comparaison porte sur des ensembles de clés : un simple
  réordonnancement ou un appel répété plus souvent n'apparaît pas. Les
  normalisations par défaut ne couvrent que les cas courants ; un
  répertoire de build qui change d'une exécution à l'autre demande une
  `--rule`.
- **bisect.** Chaque commit est recompilé dans un worktree sous
  `$TMPDIR`. Le build doit donc fonctionner depuis un checkout neuf, et le
  temps de build domine. Après un `kill -9` de blametrace, un worktree
  peut rester : `git worktree prune` le retire une fois le répertoire
  temporaire supprimé.
- **debuginfod.** Il est désactivé par défaut, pour qu'aucun accès réseau
  ne se fasse en silence. `--debuginfod` l'autorise, pour symboliser des
  bibliothèques système sans paquets de débogage.

---

## Licence

[MIT](LICENSE).
