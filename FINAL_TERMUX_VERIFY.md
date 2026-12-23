# SAtella V221 — verificação offline no aparelho

Instalação permanece bloqueada. O V221 não contém um plugin AML/TTS nativo completo.
A compilação real de objetos ARM64, quando possível, não equivale à linkagem de um plugin.
A execução do laboratório não valida o ABI do alvo real do jogo, nem a compatibilidade AML 1.4/1.5.
Shadow continua proibido para produção; Fixed não encaminha argumentos em pilha com captura ativa.
O laboratório anterior só observava alguns retornos; esta revisão acrescenta probe assembly dos
registradores e flags, captura separada por wrapper e SIGTRAP esperado (SIGILL não é sucesso).
A fila MPSC pode bloquear o consumidor atrás de um produtor permanentemente interrompido.

## Execução
Primeiro confira a revisão exata do GitHub e faça checkout limpo da branch experimental em
uma pasta nova. Não execute scripts baixados sem revisão independente. Use o SHA de 40
caracteres aprovado externamente, não o hash fornecido pelo próprio script:
`bash SATELLA_FINAL_TERMUX_VERIFY.sh --approved-commit SHA_APROVADO`.
Saídas: 0 = todos os checks passaram; 1 = houve FAIL; 77 = há SKIP, sem FAIL.
Os relatórios ficam em uma pasta exclusiva privada em HOME; os logs de compilação e execução
não são excluídos. Apenas o resumo sem valores de credenciais é copiado automaticamente.
Não publicar relatórios do aparelho. Arquivos .so são apenas inventariados/hasheados;
fontes históricos são auditados pela allowlist e padrões de possíveis literais, sem imprimir
linhas ou valores. A pesquisa de padrões não garante ausência de segredos.
Não há acesso a marcadores de consumo, chamada Gemini, instalação, execução GTA ou GlossHookDelete.

## Limitações
EINTR e short read são testados por injeção de syscall; a leitura real de memória usa somente
o próprio processo. O laboratório de GlossHook real anterior não foi importado; o teste de lifecycle
é simulado. O pipeline é mock e não implementa worker TTS real. Faltam ABI do alvo, link nativo
com AML e integração real do transporte, decodificador e áudio funcional de V20953.

## Resultado real na VM de desenvolvimento x86_64

Execução da suíte em cópia isolada e commit local sintético (conteúdo verificado via blobs Git):
**PASS=12 FAIL=0 SKIP=18**. Código de saída 77. A syscall process_vm_readv no próprio
processo retornou EPERM nesta VM: o teste V218_CAPTURE foi ignorado, o MPSC executou os
outros testes e os casos EINTR/short read injetados. V218_MONITOR, SRS, MPSC, quatro capacidades,
lifecycle mock, V220/V221 mock, fixtures do verificador e auditor ELF negativo passaram.
O Clang não está disponível nesta VM; objetos e execução dinâmica ARM64 seguem pendentes.
O aparelho, mods, V20953 e AML reais não foram acessados nem validados.

## V221.1 — travessia segura e finalização resiliente

O diagnóstico no Moto G54 confirmou: abrir "/" com O_RDONLY|O_DIRECTORY falha
com EACCES (13), mas O_PATH funciona. A leitura agora abre a raiz e cada
diretório intermediário com O_PATH|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC quando
disponível, confirma o tipo por fstat e usa descritores relativos. O arquivo
final continua exigindo O_RDONLY|O_NOFOLLOW, tipo regular, tamanho limitado e
estabilidade durante a leitura. Não há fallback que siga links simbólicos.

Se a gravação de JSON, TXT ou manifesto falhar, a finalização registra FAIL,
tenta salvar FINAL_TERMUX_STATUS.txt separadamente e ainda imprime/tenta copiar
o resumo sanitizado. O manifesto de hashes não é produzido se os relatórios
estiverem incompletos. Em caso de falha na finalização, o resumo final e o
arquivo STATUS (se disponível) prevalecem sobre os snapshots JSON/TXT anteriores.

Fixtures de regressão simulam a negação de abertura de diretórios O_RDONLY,
testam rejeição de links intermediários e finais, FIFO, limite de tamanho e
caminho inválido; verificam hashes, colisão de relatório sem sobrescrita e falha
de leitura durante a finalização, com cópia simulada sem dados privados.
A simulação em Linux não substitui a nova execução real no Android.
