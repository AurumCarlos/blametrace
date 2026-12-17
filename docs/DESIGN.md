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
