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
