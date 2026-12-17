# blametrace — décisions de conception

Ce document note les choix techniques qui avaient plusieurs options
raisonnables, l'option retenue et pourquoi.

## Tracer

### Entrée et sortie des syscalls : `PTRACE_GET_SYSCALL_INFO`

Options :

1. Alterner un booléen « dans un syscall » par tid à chaque arrêt
   `SIGTRAP|0x80`, puis lire les registres avec `PTRACE_GETREGS`.
2. Demander au noyau avec `PTRACE_GET_SYSCALL_INFO` (Linux ≥ 5.3).

**Retenu : 2.** Le noyau indique lui-même s'il s'agit d'une entrée ou d'une
sortie. On ne peut donc pas se désynchroniser, par exemple après un
`execve`, un attachement en plein syscall ou un syscall redémarré. Le même
appel donne aussi le numéro, les six arguments, la valeur de retour et
l'architecture (`AUDIT_ARCH_X86_64`). Les syscalls 32 bits (`int 0x80`) et
x32 sont ignorés, avec un avertissement unique. La structure est mise à
zéro avant l'appel pour que valgrind, qui ne connaît pas cette requête, la
considère comme initialisée.

### Arrêts filtrés par seccomp-BPF (mode par défaut)

Avec `PTRACE_SYSCALL`, le noyau arrête le programme deux fois par appel
système (entrée et sortie), même pour les `read` et `write` qui ne nous
intéressent pas. Par défaut, le fils installe donc un filtre seccomp-BPF
juste avant `execvp`. Le filtre renvoie :

- `SECCOMP_RET_TRACE` pour les syscalls interceptés, pour
  `io_uring_setup`, et pour tout appel d'une autre ABI ;
- `SECCOMP_RET_ALLOW` pour le reste, qui s'exécute sans aucun arrêt.

**Une seule source de vérité.** `bt_seccomp_build` génère le filtre à
partir de la table de `syscalls.c`, celle du décodeur. Ajouter un appel à
la table suffit. `unlink*` et `rename*` n'entrent dans le filtre qu'avec
`--extra`.

**Autres ABI.** Le filtre vérifie `arch` avant le numéro. Les appels i386
et x32 (mêmes numéros avec le bit `0x40000000`) ne sont jamais confondus
avec des appels x86-64, et ne passent pas en silence : ils arrivent au
traceur, qui affiche le même avertissement que l'ancien mode. Ils ne sont
pas bloqués, car un programme tracé doit se comporter comme d'habitude. Un
programme 32 bits garde donc un arrêt par appel.

**Côté traceur.** Les threads sont relancés avec `PTRACE_CONT`. Sur
`PTRACE_EVENT_SECCOMP`, l'événement est décodé et la pile déroulée, puis le
thread est relancé avec `PTRACE_SYSCALL` pour obtenir la valeur de retour.
La règle est : `PTRACE_SYSCALL` tant qu'un appel est en attente de son
retour, `PTRACE_CONT` sinon. Elle couvre aussi les arrêts intermédiaires :
`PTRACE_EVENT_EXEC` d'un `execve` réussi, ou signal reçu pendant un
`connect` bloquant. Cela suppose Linux ≥ 4.8, où l'arrêt seccomp vient
après l'arrêt d'entrée ; `PTRACE_GET_SYSCALL_INFO` impose déjà 5.3.

**Ordre d'installation.** Le filtre est posé après le `SIGSTOP` initial,
donc après `PTRACE_O_TRACESECCOMP`. Sans cette option, un
`SECCOMP_RET_TRACE` ferait échouer l'appel avec `ENOSYS`. Si
l'installation échoue, blametrace s'arrête avec un message qui propose
`--no-seccomp`, plutôt que de produire une trace vide.

**Conséquence de `NO_NEW_PRIVS`.** Un processus non privilégié ne peut
installer un filtre qu'après `prctl(PR_SET_NO_NEW_PRIVS, 1)`. Ce réglage
est hérité et irréversible : **les binaires setuid ou setgid (`sudo`,
`ping`, `su`…) et les capabilities de fichiers n'obtiennent pas leurs
privilèges sous blametrace.** Pour un utilisateur normal, rien ne change
en pratique, car le noyau refuse déjà cette élévation à un processus
tracé par un traceur non privilégié. La différence est visible quand
blametrace est lancé par root : avec `--no-seccomp`, un binaire setuid
garde son effet. Le programme tracé peut aussi observer `NoNewPrivs: 1` et
`Seccomp: 2` dans `/proc/self/status`.

**Filtres empilés.** Quand plusieurs filtres seccomp s'appliquent, le noyau
retient la réponse la plus restrictive, et `ERRNO` l'emporte sur `TRACE`.
Si un filtre posé avant blametrace (profil Docker par défaut, systemd,
sandbox) refuse un appel, le traceur n'est donc pas prévenu : cette
tentative manque à la trace. Avec `--no-seccomp`, l'arrêt a lieu avant les
filtres et la tentative est visible. `t_uring.sh` vérifie ce cas quand il
se présente, ce qui arrive dans le conteneur de la CI. `ptrace` lui-même
n'a besoin d'aucun privilège supplémentaire dans un conteneur Docker : le
profil par défaut l'autorise depuis Linux 4.8.

**Équivalence.** `--no-seccomp` garde l'ancien mode. `t_seccomp.sh`
compare les traces JSON des deux modes octet par octet, après avoir
neutralisé ce qui change à chaque exécution : horodatages, numéros de
pid/tid et adresses (ASLR).

### `PTRACE_TRACEME` plutôt que `PTRACE_SEIZE`

C'est imposé par le cahier des charges. Le fils fait `PTRACE_TRACEME`, puis
`raise(SIGSTOP)` avant `execvp`, afin que le traceur pose ses options
(`TRACESYSGOOD | TRACEEXEC | TRACECLONE | TRACEFORK | TRACEVFORK | EXITKILL`)
avant l'exec. Sinon, l'exec produirait un `SIGTRAP` classique et les
premiers threads ne seraient pas suivis.

**Limite connue :** sans `SEIZE`, un *group-stop* (par exemple un
`SIGSTOP` ou un Ctrl-Z envoyé au programme tracé) n'est pas maintenu. On le
détecte (`PTRACE_GETSIGINFO` échoue avec `EINVAL`), mais la seule action
possible est de relancer le thread. `PTRACE_SEIZE` + `PTRACE_LISTEN`
corrigerait cela.

### io_uring : un angle mort signalé

Un programme qui utilise io_uring dépose ses requêtes (`openat`, `connect`,
`read`…) dans une mémoire partagée avec le noyau, qui les exécute sans
appel système correspondant. Ni `ptrace` ni seccomp ne les voient. Une
trace sans `connect` ne prouve donc rien pour un tel programme.

blametrace ne peut pas combler ce trou, mais il le signale : le premier
`io_uring_setup` de chaque processus déclenche un avertissement sur stderr
et, en JSON, `{"type":"warning","time","pid","tid","kind":"io_uring",
"message"}`. `kind` est stable, `message` est destiné à l'humain.

- L'avertissement part à l'entrée de l'appel. Il est donc aussi émis si
  le noyau refuse ensuite la création de l'anneau (io_uring désactivé par
  sysctl, par exemple) : mieux vaut un avertissement de trop qu'un angle
  mort passé sous silence. Exception : un filtre seccomp extérieur qui
  refuse l'appel (voir plus haut). L'anneau n'existe alors pas, et il n'y a
  rien à signaler.
- Un processus qui utilise un anneau hérité de son parent n'appelle pas
  `io_uring_setup` : seul le parent est signalé.
- `diff` et `bisect` ignorent ces enregistrements, qui ne sont pas des
  comportements comparables.

### Nouveaux threads et processus

Une tâche auto-attachée (clone/fork/vfork) commence par un arrêt `SIGSTOP`.
Ce premier arrêt peut arriver *avant* l'événement `PTRACE_EVENT_CLONE` du
parent. Tout tid inconnu renvoyé par `waitpid(-1, __WALL)` est donc
enregistré à la volée, et son premier `SIGSTOP` est consommé. Le tgid de
chaque tâche est lu dans `/proc/<tid>/status`. On ne le déduit pas du type
d'événement, car `clone()` sans `CLONE_THREAD` peut produire un
`PTRACE_EVENT_CLONE` pour un nouveau processus.

### `execve` depuis un thread qui n'est pas le leader

Le thread qui fait l'exec prend le tid du leader. `PTRACE_GETEVENTMSG` sur
`PTRACE_EVENT_EXEC` donne l'ancien tid. L'événement `execve` en attente est
transféré vers le tid du leader. Le syscall que le leader avait en cours ne
se terminera jamais : il est émis avec le drapeau `BT_EV_NO_EXIT` (affiché
`= ?`).

### Signaux

* Arrêt de livraison de signal : le signal est réinjecté tel quel au
  `PTRACE_SYSCALL` suivant. Seuls les `SIGTRAP` produits par ptrace (arrêts
  de syscall et événements) et le `SIGSTOP` initial des tâches
  auto-attachées sont absorbés.
* blametrace installe pour `SIGINT` et `SIGQUIT` un gestionnaire qui ne
  fait rien, plutôt que `SIG_IGN`. Un Ctrl-C vise le programme tracé, qui
  est dans le même groupe de processus. `SIG_IGN` serait hérité à travers
  `execve`, alors qu'un gestionnaire est réinitialisé : le programme tracé
  garde donc ses dispositions par défaut.
* Le code de sortie de `blametrace run` est celui du programme tracé, ou
  128 + signal s'il a été tué, comme dans un shell. Les erreurs propres à
  blametrace donnent 255, et les erreurs d'usage donnent 2.

### Lecture de la mémoire du programme tracé

`process_vm_readv` échoue en bloc si un iovec chevauche une page non
mappée. La lecture se fait donc page par page : une chaîne qui se termine
juste avant une page non mappée reste lisible. Une chaîne non terminée est
renvoyée tronquée et marquée comme telle. Les chaînes sont limitées à
4096 octets et `argv` à 64 entrées.

### Flags d'`open`

Les valeurs sont celles du noyau x86-64, codées en dur. Sur 64 bits, la
glibc définit `O_LARGEFILE` à 0, ce qui masquerait le bit s'il est présent
dans l'argument brut. Les valeurs composées (`O_TMPFILE`, `O_SYNC`) sont
testées avant leurs composantes. Le mode n'est affiché que si `O_CREAT` ou
`O_TMPFILE` est présent, car sinon le registre contient une valeur sans
signification.

### Forme compacte des appels

La forme texte suit l'exemple du cahier des charges : `connect(127.0.0.1:8080)`
masque le descripteur de socket, et `AT_FDCWD` est omis. La forme
« normalisée », utilisée plus tard par `diff` et `bisect`, remplace tout
autre descripteur par `<fd>`.

## Unwind et symbolisation

### Un `Dwfl` par processus, attaché sans ptrace

Chaque processus tracé (tgid) a son propre `Dwfl`, créé paresseusement au
premier événement. On appelle `dwfl_linux_proc_report`, puis
`dwfl_linux_proc_attach(dwfl, pid, true)` : blametrace est déjà le
traceur et le thread est arrêté à l'entrée du syscall, donc libdwfl ne
doit ni s'attacher ni se détacher. Le `Dwfl` est détruit après un `execve`
réussi (`PTRACE_EVENT_EXEC`) et quand le dernier thread du processus
disparaît.

### Thread créé pendant l'unwind

Options :

1. Suspendre tout le processus pendant l'unwind.
2. Ne dérouler que le thread arrêté.

**Retenu : 2.** On appelle seulement `dwfl_getthread_frames(dwfl, tid)`
sur le thread arrêté au syscall, jamais `dwfl_getthreads`. Pour retrouver
ce tid, libdwfl peut parcourir `/proc/<pid>/task`. Un thread créé pendant
ce parcours peut y apparaître ou non, mais il n'est jamais touché : seuls
les registres et la mémoire du tid arrêté sont lus. Le nouveau thread sera
connu par `PTRACE_EVENT_CLONE` (ou par son premier arrêt s'il arrive
avant). Les autres threads continuent de tourner. La pile du thread arrêté
ne peut pas changer sous nos pieds, sauf si un autre thread écrit
délibérément dedans, ce qui est un cas pathologique et accepté.

### Liste des modules périmée

Le `Dwfl` d'un processus est créé à son premier événement, souvent un
`openat` émis par ld.so, avant que la libc soit mappée. Plus tard, un
`dlopen` ajoute aussi des modules. Quand une frame tombe hors de tout
module connu, la liste est relue depuis `/proc/<pid>/maps` et la pile est
déroulée à nouveau, une seule fois par événement. On fait un rapport
complet (`dwfl_report_begin`) plutôt qu'un ajout (`dwfl_report_begin_add`),
pour que les modules démappés disparaissent. Sinon, un nouveau mapping à
une adresse recyclée entrerait en conflit avec un module périmé.

### Événements du lanceur

Entre le `fork` et l'`execve` du programme, le processus racine exécute
encore le code de blametrace. Ses événements (l'`execve` initial) sont
marqués `BT_EV_LAUNCHER` et ne sont pas déroulés. Sinon, ils seraient
attribués aux sources de blametrace.

### Clé du cache de symboles et PIE/ASLR

La clé est « chemin du module + build-id + adresse relative au début du
module ». Elle ne dépend donc pas de l'adresse de chargement : un
exécutable PIE chargé à une autre adresse, ou un processus forké, réutilise
les entrées. Un binaire recompilé au même chemin change de build-id et ne
réutilise pas d'anciennes entrées. Les adresses de retour (toutes les
frames sauf la première) sont recherchées à `pc - 1`, l'instruction
`call`, sinon on obtiendrait la ligne qui suit l'appel.

### Chemins source canoniques

Le fichier d'une ligne DWARF est joint à `DW_AT_comp_dir` s'il est
relatif, puis passé à `realpath`, avec un cache. Un projet compilé via un
lien symbolique (gcc enregistre alors `$PWD` comme `comp_dir`) donne donc
les mêmes chemins qu'un projet compilé directement. C'est la condition
pour que l'attribution par préfixe de dépôt soit fiable.

### debuginfod désactivé par défaut

libdwfl télécharge les informations de débogage manquantes si
`DEBUGINFOD_URLS` est défini, ce qui est le cas par défaut sur Arch. Pour
qu'une trace ne fasse jamais d'accès réseau implicite, blametrace retire
cette variable de son propre environnement avant de créer le premier
`Dwfl`. C'est fait après le `fork` du programme tracé, qui garde donc
l'environnement de l'utilisateur. L'option `--debuginfod` réactive le
téléchargement : les frames de la libc gagnent alors leurs noms internes,
mais l'attribution, qui ne dépend que des sources du dépôt, n'en a pas
besoin.

### Binaires strippés

Si l'exécutable du programme tracé n'a pas de DWARF, blametrace affiche
un avertissement unique. Il n'avertit pas pour les outils système que le
programme lance (`/bin/true`, `sh`…), qui sont presque toujours strippés.
Les événements sont tracés normalement, mais ne peuvent pas être attribués.

## Attribution et blame

### Frame retenue

On retient la frame la plus interne dont le fichier source canonique
(après `realpath`) se trouve sous la racine canonique du dépôt
(`git rev-parse --show-toplevel`, puis `realpath`) et qui a un numéro de
ligne. La comparaison exige un séparateur : `/a/repo` ne correspond pas à
`/a/repo2/x.c`. Si aucune frame ne correspond, la sortie affiche
`<no frame in repo>`. C'est le cas des chargements faits par ld.so et de
l'`execve` initial du lanceur.

### Révision et lignes non committées : `--contents`

Le cahier des charges demande à la fois un blame sur le `HEAD` enregistré
au démarrage et l'affichage « Not Committed Yet » pour les lignes non
committées. `git blame <rev> -- f` ne peut pas faire les deux : il annote
la version committée de `f`, alors que les numéros de ligne DWARF sont
ceux du fichier compilé, c'est-à-dire de l'arbre de travail.

Options :

1. `git blame <HEAD> -- f` : numéros faux dès qu'une modification non
   committée décale les lignes, et jamais de « Not Committed Yet ».
2. `git blame -- f` (arbre de travail, sans révision) : les numéros sont
   justes, mais l'historique part du `HEAD` courant, qui peut avoir bougé
   pendant l'exécution.
3. `git blame --porcelain -L n,n --contents <f> <HEAD enregistré> -- <f>`.

**Retenu : 3.** On annote le fichier tel qu'il est sur disque, en
remontant l'historique depuis la révision enregistrée (validée par
`git rev-parse --verify --end-of-options <rev>^{commit}`). Les lignes
décalées par une modification non committée gardent leur commit d'origine.
Les lignes modifiées reviennent avec le commit nul. Avec `--contents`, git
nomme leur auteur `External file (--contents)` : blametrace les présente
comme un `git blame` ordinaire, `Not Committed Yet`. Un fichier absent de
la révision (nouveau, non suivi) donne `no such path` : toutes ses lignes
sont non committées. `--rev` permet de choisir une autre révision.

Si les fichiers suivis diffèrent de la révision (`git diff --quiet <rev>`),
un avertissement est affiché au démarrage.

**Limite :** blametrace ne peut pas savoir si le binaire a été compilé à
partir de la version actuelle des sources. Un binaire périmé donne des
numéros de ligne qui ne correspondent plus.

### Exécution de git

Un seul module (`proc`) lance les programmes externes : `fork`, `execvp`
avec un tableau d'arguments, stdin sur `/dev/null`, stdout et stderr lus
ensemble avec `poll`, pour qu'aucun tube plein ne bloque. Un tube
`O_CLOEXEC` remonte l'errno d'un `execvp` raté. `LC_ALL=C` est fixé dans
le fils pour que les messages de git soient analysables. Il n'y a jamais
de shell : un nom de fichier ou une révision ne peut pas être interprété.
Les chemins passent après `--`, et les révisions après
`--end-of-options`.

L'appel est synchrone dans la boucle du traceur, et le fils git est
récolté par son propre `waitpid(pid)` avant de rendre la main. Le
`waitpid(-1, __WALL)` du traceur ne peut donc pas le voler. Les résultats
sont mis en cache par (fichier, ligne), y compris les échecs, avec un
avertissement unique par fichier.

### Sans dépôt

Si le dossier courant n'est pas un dépôt git, blametrace affiche un
avertissement et trace sans attribution. Un `--repo` ou un `--rev`
explicite invalide est une erreur d'usage (code 2). `--no-blame` désactive
complètement git, pour un traçage brut plus rapide.

## Sortie JSON Lines

### Format

Le fichier contient un objet JSON par ligne. La première ligne est
`{"type":"meta",...}` (format, argv, dépôt, commit enregistré, état modifié
ou non, heure de début). Chaque syscall donne un `{"type":"event",...}`.
La dernière ligne est `{"type":"exit","status":N}`. Les consommateurs, dont
`diff`, ignorent les types qu'ils ne connaissent pas.

Un événement contient : `seq`, `time` (ISO 8601 UTC, en microsecondes),
`pid`, `tid`, `syscall`, `call` (forme texte), `signature` (forme
normalisée, avec des descripteurs `<fd>`), `args` (objets `name`, `type`,
`value`, et `raw` pour les entiers et les flags ; `sockaddr` est
structuré), `ret`, `errno`, `flags` (`launcher`, `no_exit`,
`unwind_partial`, `no_debuginfo`), `stack` (`pc`, `module`, `function`,
`file`, `line`), `frame` (indice de la frame retenue), `location` (chemin
relatif au dépôt, ligne, fonction) et `blame` (`commit`, `uncommitted`,
`author`, `author_mail`, `author_time`, `author_tz`, `date`, `summary`,
`orig_file`, `orig_line`). Une valeur absente vaut `null`, et la clé est
toujours présente.

### Chemins qui ne sont pas en UTF-8

Un chemin Linux est une suite d'octets, alors qu'une chaîne JSON doit être
en UTF-8.

Options :

1. Remplacer les octets invalides par U+FFFD : deux chemins distincts
   peuvent alors devenir identiques, ce qui fausse `diff`.
2. `\u00XX` : ambigu, car on ne distingue plus l'octet 0xE9 du caractère
   « é ».
3. *surrogateescape* (comme Python) : un octet invalide `XX` est écrit
   `\udcXX`, un surrogate isolé que l'UTF-8 valide ne peut pas produire.

**Retenu : 3.** L'aller-retour est exact avec le parseur de blametrace, et
les parseurs tolérants comme `jq` remplacent ces caractères au lieu
d'échouer.

### Parseur

Le parseur est écrit à la main, en descente récursive, avec une profondeur
limitée à 64. `\u0000` est refusé, car les chaînes sont des chaînes C. Les
nombres entiers sont conservés exactement dans un `int64_t`. Il sert à
`diff`, et à l'utilitaire de test `jsonl_query` qui valide chaque ligne et
en extrait des champs pour les tests shell. On n'a ainsi besoin ni de `jq`
ni de Python.

## diff

### Ce qu'est un « comportement »

Chaque événement d'une trace est réduit à une **clé** : sa `signature`
normalisée, suivie de ` = ok`, ` = ERRNO` ou ` = ?` (pas de retour observé).
Chaque trace devient un ensemble de clés. On compte les occurrences, mais
elles ne sont qu'affichées (`[xN]`).

Options écartées :

- **Inclure la pile dans la clé.** Un simple refactoring (une fonction
  renommée, des lignes déplacées) ferait alors apparaître des
  « changements de comportement » qui n'en sont pas. La pile et le blame
  restent des informations affichées, pas des critères de comparaison.
- **Comparer des séquences** (un diff ordonné, à la LCS). Avec des threads
  et des processus, l'ordre des syscalls varie d'une exécution à l'autre,
  donc un diff ordonné serait bruité. Comparer des ensembles est stable ;
  on ne voit pas les simples réordonnancements, ce qui est voulu.
- **Inclure le nombre d'occurrences dans la clé.** Une boucle qui fait un
  tour de plus ne doit pas compter comme un comportement nouveau.

La valeur de retour exacte n'entre pas dans la clé : un fd 3 ou 4 ne
compte pas, seul le succès ou l'erreur compte. `--ignore-result` retire
aussi cette distinction.

### Normalisation

Les règles sont des paires `REGEX=>REMPLACEMENT` en ERE POSIX
(`<regex.h>` de la libc, donc sans dépendance). Elles s'appliquent dans
l'ordre, chacune à toutes les occurrences, avec la sémantique de
`sed s///g`, correspondances vides comprises. Dans le remplacement,
`\1`..`\9` et `\\` sont reconnus. Une référence à un groupe inexistant
est refusée dès le chargement.

Règles par défaut (désactivables avec `--no-default-rules`) :

| motif | devient |
|---|---|
| `/proc/1234/...` | `/proc/<pid>/...` |
| `/tmp/xxx`, `/var/tmp/xxx` (premier composant) | `/tmp/<tmp>` |
| port 32768–65535 à la fin d'un `connect(...)` | `<eport>` |

Les descripteurs de fichiers sont déjà `<fd>` dans la `signature`, qui est
produite par `run`. Le port n'est normalisé que dans `connect`, et en fin
de signature : un nom de fichier comme `a:40000)` n'est pas touché. Les
règles utilisateur passent après celles par défaut (`--rule`, répétable ;
`--rules FICHIER`, une règle par ligne, `#` pour les commentaires).

### Sortie

Les ajouts sont listés dans l'ordre de leur première apparition dans B,
avec la localisation et le **blame de B** , c'est-à-dire le
dernier commit qui a modifié la ligne. Ce n'est pas forcément celui qui a
introduit le comportement : si un appel inchangé reçoit un nouvel argument,
seul `bisect` trouve l'origine. Les retraits viennent ensuite, dans l'ordre de
A, avec seulement leur localisation dans A. Code de sortie : 0 si les
comportements sont identiques, 1 s'il y a des différences, 2 en cas
d'erreur, comme `diff(1)`. Le résumé « N added, M removed » est écrit sur
stderr pour que stdout reste exploitable. `--json` produit une ligne
`{"change","key","syscall","call","errno","count","location","blame"}`
par différence.

## bisect

### Isolation : un worktree temporaire

`git bisect` dans le checkout de l'utilisateur déplacerait son HEAD et
pourrait écraser des fichiers non commités. Un `git clone` temporaire
serait isolé mais coûteux, et ne verrait pas les commits non poussés
d'autres branches. **Retenu :** `git worktree add --detach` dans
`$TMPDIR/blametrace-bisect.XXXXXX/worktree` (`mkdtemp`). Les objets sont
partagés, la création est quasi instantanée, et l'état de bisect
(`refs/bisect/*`, `BISECT_LOG`) est propre au worktree : le checkout et
le HEAD de l'utilisateur ne bougent pas, ce que le test vérifie.

Le programme est lancé depuis le répertoire du worktree qui correspond au
répertoire courant. Un chemin absolu vers un fichier du dépôt est
transposé dans le worktree, pour ne pas tracer le binaire du checkout
principal.

### Le prédicat

`git bisect run` lance `blametrace __bisect-step CONFIG` sur chaque
commit. CONFIG est un fichier JSON dans le répertoire temporaire, qui
contient le build, la regex, l'argv, les règles de normalisation et le
`LC_ALL` d'origine. On évite ainsi de faire transiter ces données par la
ligne de commande que git passe à son shell. git cite chaque argument
(`sq_quote`), et nos arguments sont nos propres chemins.

Le prédicat :

1. lance le build avec `sh -c CMD`. C'est **la seule exception** à la
   règle « pas de shell » : `--build` est une ligne de commande écrite par
   l'utilisateur pour son propre build (`make -j8 && …`). L'exécuter via
   `sh` est le contrat de l'option, comme `git bisect run` le fait
   lui-même. Rien d'autre (révisions, chemins, regex) ne passe par un
   shell. Si le build échoue → **125** (git saute le commit) ;
2. trace le programme en appelant `run --json` dans le même processus.
   La sortie du programme va dans un log, pour ne pas polluer celle de
   git ;
3. calcule pour chaque événement la clé de `diff`
   (`signature normalisée = ok|ERRNO|?`) et y applique `--match`
   (ERE POSIX). S'il y a une correspondance → **1** (bad), et l'événement
   est enregistré pour le rapport ; sinon → **0** (good). Si la trace est
   incomplète, ou en cas d'erreur interne → **128**, ce qui fait
   abandonner `git bisect run`.

`git` est lancé avec `LC_ALL=C` (`proc.c`), et le prédicat hérite de cet
environnement. Il remet donc le `LC_ALL` de l'utilisateur avant le build
et la trace : sans cela, le comportement observé pourrait changer, par
exemple avec l'ouverture de `locale-archive`.

### Bornes vérifiées

Avant de bisecter, le prédicat est lancé sur `--bad` (le comportement doit
y apparaître) puis sur `--good` (il ne doit pas y apparaître). Sans cette
vérification, une regex fausse ou des bornes inversées donneraient une
réponse sans aucun sens. Le coût est de deux builds de plus. Si une borne
est fausse ou ne compile pas, le code de sortie est 1, avec un message
explicite.

### Lecture du résultat

Le texte de git change selon les versions : « is the first bad commit »
en 2.4x, « is the first 'bad' commit » en 2.5x. Le premier commit fautif
est donc lu dans `refs/bisect/bad` du worktree, une fois
`git bisect run` terminé avec succès. Seul le cas « il ne reste que des
commits sautés » dépend du texte, pour afficher la liste des candidats
(code de sortie 1).

### Nettoyage garanti

Le nettoyage (`git worktree remove --force`, ou à défaut `rm -rf` via
`nftw` puis `git worktree prune`, puis suppression du répertoire
temporaire) est fait sur tous les chemins de sortie. En cas de signal :

- SIGINT, SIGTERM, SIGHUP et SIGQUIT sont interceptés pendant toute la
  durée de vie du worktree ;
- les enfants (git, et à travers lui le prédicat, `make` et le programme
  tracé) sont lancés dans **leur propre groupe de processus**. Le
  gestionnaire envoie SIGTERM à tout le groupe, ce qui ne laisse aucun
  build orphelin écrire dans un worktree en cours de suppression. Le
  traceur utilise `PTRACE_O_EXITKILL`, donc le programme tracé meurt avec
  lui. Les signaux sont bloqués entre `fork()` et la publication du
  groupe, pour qu'aucun signal ne passe entre les deux ;
- après le nettoyage, blametrace se termine par le même signal
  (`raise`), comme l'attend le shell appelant. Le code est 128+N.

Un `kill -9` ne peut pas être intercepté. Dans ce cas, le worktree reste
dans `$TMPDIR`, et `git worktree prune` le retire une fois le répertoire
supprimé.
