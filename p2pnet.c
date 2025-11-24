#include "p2pnet.h"

// Variável global para controle de saída
static int running = 1;

// =============================================================================
// FUNÇÕES DE UTILIDADE
// =============================================================================

/**
 * @brief Inicializa o estado do peer com os valores padrão e argumentos de linha de comando.
 */
void initialize_peer_state(PeerState *state, int argc, char *argv[]) {
    // Valores padrão
    strcpy(state->pr_addr, DEFAULT_ADDR);
    state->pr_port = DEFAULT_PRPORT;
    state->lnk_port = -1; // Deve ser fornecido
    state->max_neighbors = -1; // Deve ser fornecido
    state->max_hopcount = -1; // Deve ser fornecido

    // Estado inicial
    state->seq_number = -1;
    state->is_joined = 0;
    state->num_internal = 0;
    state->num_external = 0;
    state->num_identifiers = 0;
    state->udp_sock_fd = -1;
    state->tcp_listen_fd = -1;
    state->max_fd = 0;

    // Processamento dos argumentos de linha de comando
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
            strcpy(state->pr_addr, argv[++i]);
        } else if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
            state->pr_port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-l") == 0 && i + 1 < argc) {
            state->lnk_port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
            state->max_neighbors = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-h") == 0 && i + 1 < argc) {
            state->max_hopcount = atoi(argv[++i]);
        } else {
            fprintf(stderr, "Erro: Argumento desconhecido ou faltando valor para %s\n", argv[i]);
            exit(EXIT_FAILURE);
        }
    }

    // Validação dos argumentos obrigatórios
    if (state->lnk_port == -1 || state->max_neighbors <= 0 || state->max_hopcount <= 0) {
        fprintf(stderr, "Uso: %s [-s addr] [-p prport] -l lnkport -n neigh -h hc\n", argv[0]);
        fprintf(stderr, "  lnkport, neigh (>0) e hc (>0) são obrigatórios.\n");
        exit(EXIT_FAILURE);
    }

    printf("Configuração do Peer:\n");
    printf("  Servidor de Peers: %s:%d (UDP)\n", state->pr_addr, state->pr_port);
    printf("  Porta de Escuta: %d (TCP)\n", state->lnk_port);
    printf("  Máx. Vizinhos (N+/N-): %d\n", state->max_neighbors);
    printf("  Máx. Saltos (HC): %d\n", state->max_hopcount);
}

/**
 * @brief Configura o socket UDP para comunicação com o servidor de peers.
 * @return File descriptor do socket UDP.
 */
int setup_udp_socket(PeerState *state) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd == -1) {
        perror("Erro ao criar socket UDP");
        return -1;
    }
    state->udp_sock_fd = fd;
    return fd;
}

/**
 * @brief Configura o socket TCP de escuta para aceitar novas conexões de peers.
 * @return File descriptor do socket TCP de escuta.
 */
int setup_tcp_listener(PeerState *state) {
    int fd;
    struct sockaddr_in addr;

    // 1. Criação do socket
    if ((fd = socket(AF_INET, SOCK_STREAM, 0)) == -1) {
        perror("Erro ao criar socket TCP");
        return -1;
    }

    // Opcional: Reutilizar endereço e porta (útil para testes)
    int opt = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) == -1) {
        perror("setsockopt(SO_REUSEADDR) falhou");
        close(fd);
        return -1;
    }

    // 2. Configuração do endereço
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY); // Escuta em todas as interfaces
    addr.sin_port = htons(state->lnk_port);

    // 3. Bind
    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) == -1) {
        perror("Erro ao fazer bind do socket TCP");
        close(fd);
        return -1;
    }

    // 4. Listen
    if (listen(fd, 5) == -1) { // 5 é o backlog (tamanho da fila de conexões pendentes)
        perror("Erro ao colocar socket em listen");
        close(fd);
        return -1;
    }

    state->tcp_listen_fd = fd;
    printf("Servidor TCP escutando na porta %d...\n", state->lnk_port);
    return fd;
}

/**
 * @brief Adiciona um file descriptor ao conjunto de leitura e atualiza o max_fd.
 */
void update_fd_set(PeerState *state) {
    FD_ZERO(&state->read_fds);
    state->max_fd = 0;

    // Adicionar STDIN para comandos do usuário
    FD_SET(STDIN_FILENO, &state->read_fds);
    state->max_fd = STDIN_FILENO;

    // Adicionar socket UDP
    if (state->udp_sock_fd != -1) {
        FD_SET(state->udp_sock_fd, &state->read_fds);
        if (state->udp_sock_fd > state->max_fd) state->max_fd = state->udp_sock_fd;
    }

    // Adicionar socket TCP de escuta
    if (state->tcp_listen_fd != -1) {
        FD_SET(state->tcp_listen_fd, &state->read_fds);
        if (state->tcp_listen_fd > state->max_fd) state->max_fd = state->tcp_listen_fd;
    }

    // Adicionar sockets dos vizinhos (internos e externos)
    for (int i = 0; i < state->num_internal; i++) {
        int fd = state->internal_neighbors[i].socket_fd;
        FD_SET(fd, &state->read_fds);
        if (fd > state->max_fd) state->max_fd = fd;
    }
    for (int i = 0; i < state->num_external; i++) {
        int fd = state->external_neighbors[i].socket_fd;
        FD_SET(fd, &state->read_fds);
        if (fd > state->max_fd) state->max_fd = fd;
    }
}

/**
 * @brief Função principal de multiplexagem de I/O (select).
 */
void main_loop(PeerState *state) {
    printf("Aguardando comandos ou conexões...\n");
    while (running) {
        update_fd_set(state);

        // select() bloqueia até que um FD esteja pronto
        int activity = select(state->max_fd + 1, &state->read_fds, NULL, NULL, NULL);

        if ((activity < 0) && (errno != EINTR)) {
            perror("Erro no select()");
            break;
        }

        // 1. STDIN (Comandos do usuário)
        if (FD_ISSET(STDIN_FILENO, &state->read_fds)) {
            handle_user_input(state);
        }

        // 2. Socket TCP de Escuta (Novas conexões de peers)
        if (state->tcp_listen_fd != -1 && FD_ISSET(state->tcp_listen_fd, &state->read_fds)) {
            handle_new_tcp_connection(state);
        }

        // 3. Sockets dos Vizinhos (Dados recebidos)
        // Iterar sobre vizinhos internos
        for (int i = 0; i < state->num_internal; i++) {
            int fd = state->internal_neighbors[i].socket_fd;
            if (FD_ISSET(fd, &state->read_fds)) {
                handle_neighbor_data(state, fd);
                // Se handle_neighbor_data fechar o socket, o loop continua, mas o FD será removido na próxima update_fd_set
            }
        }
        // Iterar sobre vizinhos externos
        for (int i = 0; i < state->num_external; i++) {
            int fd = state->external_neighbors[i].socket_fd;
            if (FD_ISSET(fd, &state->read_fds)) {
                handle_neighbor_data(state, fd);
            }
        }

        // 4. Socket UDP (Respostas do Servidor de Peers)
        // O tratamento de respostas UDP será feito de forma síncrona dentro das funções de protocolo (e.g., register_peer)
        // para simplificar o fluxo de REG/UNR/PEERS, que são operações de requisição-resposta.
        // No entanto, o socket UDP é mantido aberto para uso futuro.
        // Se fosse necessário receber mensagens UDP assíncronas, o tratamento seria aqui.
    }
}

// =============================================================================
// FUNÇÕES DE PROTOCOLO COM SERVIDOR DE PEERS (UDP) - Implementação Síncrona
// =============================================================================

/**
 * @brief Envia uma mensagem UDP e espera pela resposta.
 * @return 0 em sucesso, -1 em falha.
 */
int send_and_receive_udp(PeerState *state, const char *message, char *response_buffer, size_t buffer_size) {
    struct sockaddr_in server_addr;
    struct timeval timeout;
    fd_set read_set;
    int n;

    // Configurar endereço do servidor
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(state->pr_port);
    if (inet_pton(AF_INET, state->pr_addr, &server_addr.sin_addr) <= 0) {
        fprintf(stderr, "Endereço IP inválido: %s\n", state->pr_addr);
        return -1;
    }

    // Enviar mensagem
    if (sendto(state->udp_sock_fd, message, strlen(message), 0,
               (struct sockaddr*)&server_addr, sizeof(server_addr)) == -1) {
        perror("Erro ao enviar UDP");
        return -1;
    }

    // Configurar timeout para a resposta
    timeout.tv_sec = 5; // 5 segundos de timeout
    timeout.tv_usec = 0;

    // Preparar o conjunto de file descriptors para select
    FD_ZERO(&read_set);
    FD_SET(state->udp_sock_fd, &read_set);

    // Esperar pela resposta
    n = select(state->udp_sock_fd + 1, &read_set, NULL, NULL, &timeout);

    if (n == -1) {
        perror("Erro no select para UDP");
        return -1;
    } else if (n == 0) {
        fprintf(stderr, "Timeout: Servidor de Peers não respondeu.\n");
        return -1;
    }

    // Receber resposta
    socklen_t len = sizeof(server_addr);
    ssize_t bytes_received = recvfrom(state->udp_sock_fd, response_buffer, buffer_size - 1, 0,
                                      (struct sockaddr*)&server_addr, &len);

    if (bytes_received == -1) {
        perror("Erro ao receber UDP");
        return -1;
    }

    response_buffer[bytes_received] = '\0';
    return 0;
}

/**
 * @brief Envia REG para o servidor de peers e recebe o número de sequência.
 * @return 0 em sucesso, -1 em falha.
 */
int register_peer(PeerState *state) {
    char message[MAX_MSG_SIZE];
    char response[MAX_MSG_SIZE];
    int seq_number;

    // Formatar mensagem REG lnkport
    snprintf(message, MAX_MSG_SIZE, "REG %d\n", state->lnk_port);

    printf("A registar no Servidor de Peers: %s", message);

    if (send_and_receive_udp(state, message, response, MAX_MSG_SIZE) == -1) {
        return -1;
    }

    // Processar resposta
    if (sscanf(response, "SQN %d", &seq_number) == 1) {
        state->seq_number = seq_number;
        state->is_joined = 1;
        printf("Registo bem-sucedido. Número de Sequência: %d\n", state->seq_number);
        return 0;
    } else if (strcmp(response, "NOK\n") == 0 || strcmp(response, "NOK") == 0) {
        fprintf(stderr, "Erro no registo: Servidor de Peers respondeu NOK.\n");
        return -1;
    } else {
        fprintf(stderr, "Resposta inesperada do Servidor de Peers: %s\n", response);
        return -1;
    }
}

/**
 * @brief Envia UNR para o servidor de peers.
 * @return 0 em sucesso, -1 em falha.
 */
int unregister_peer(PeerState *state) {
    char message[MAX_MSG_SIZE];
    char response[MAX_MSG_SIZE];

    if (state->seq_number == -1) {
        printf("Peer não está registado.\n");
        return 0;
    }

    // Formatar mensagem UNR seqnumber
    snprintf(message, MAX_MSG_SIZE, "UNR %d\n", state->seq_number);

    printf("A desregistar do Servidor de Peers: %s", message);

    if (send_and_receive_udp(state, message, response, MAX_MSG_SIZE) == -1) {
        return -1;
    }

    // Processar resposta
    if (strcmp(response, "OK\n") == 0 || strcmp(response, "OK") == 0) {
        printf("Desregisto bem-sucedido.\n");
        state->seq_number = -1;
        state->is_joined = 0;
        return 0;
    } else if (strcmp(response, "NOK\n") == 0 || strcmp(response, "NOK") == 0) {
        fprintf(stderr, "Erro no desregisto: Servidor de Peers respondeu NOK.\n");
        return -1;
    } else {
        fprintf(stderr, "Resposta inesperada do Servidor de Peers: %s\n", response);
        return -1;
    }
}

/**
 * @brief Envia PEERS para o servidor de peers e recebe a lista.
 * @param peers_list Buffer para armazenar a lista de peers.
 * @param list_size Ponteiro para o tamanho da lista.
 * @return 0 em sucesso, -1 em falha.
 */
int get_peers_list(PeerState *state, PeerNeighbor *peers_list, int *list_size) {
    char message[MAX_MSG_SIZE] = "PEERS\n";
    char response[MAX_MSG_SIZE * 10]; // Buffer maior para a lista
    int n;

    printf("A solicitar lista de peers: %s", message);

    // O protocolo PEERS é especial: a resposta pode ser longa e multi-linha.
    // Vamos usar uma abordagem síncrona com um buffer grande, assumindo que o servidor
    // de peers enviará a resposta completa (LST...terminada em linha vazia) de uma vez.
    // Em um ambiente de produção, seria necessário um loop de leitura mais robusto.

    struct sockaddr_in server_addr;
    struct timeval timeout;
    fd_set read_set;

    // Configurar endereço do servidor
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(state->pr_port);
    if (inet_pton(AF_INET, state->pr_addr, &server_addr.sin_addr) <= 0) {
        fprintf(stderr, "Endereço IP inválido: %s\n", state->pr_addr);
        return -1;
    }

    // Enviar mensagem
    if (sendto(state->udp_sock_fd, message, strlen(message), 0,
               (struct sockaddr*)&server_addr, sizeof(server_addr)) == -1) {
        perror("Erro ao enviar PEERS UDP");
        return -1;
    }

    // Configurar timeout para a resposta
    timeout.tv_sec = 5; // 5 segundos de timeout
    timeout.tv_usec = 0;

    // Preparar o conjunto de file descriptors para select
    FD_ZERO(&read_set);
    FD_SET(state->udp_sock_fd, &read_set);

    // Esperar pela resposta
    n = select(state->udp_sock_fd + 1, &read_set, NULL, NULL, &timeout);

    if (n == -1) {
        perror("Erro no select para PEERS UDP");
        return -1;
    } else if (n == 0) {
        fprintf(stderr, "Timeout: Servidor de Peers não respondeu à PEERS.\n");
        return -1;
    }

    // Receber resposta
    socklen_t len = sizeof(server_addr);
    ssize_t bytes_received = recvfrom(state->udp_sock_fd, response, sizeof(response) - 1, 0,
                                      (struct sockaddr*)&server_addr, &len);

    if (bytes_received == -1) {
        perror("Erro ao receber PEERS UDP");
        return -1;
    }
    response[bytes_received] = '\0';

    // Processar resposta
    char *token = strtok(response, "\n");
    if (token == NULL || strcmp(token, "LST") != 0) {
        fprintf(stderr, "Resposta PEERS inesperada ou incompleta.\n");
        return -1;
    }

    *list_size = 0;
    token = strtok(NULL, "\n");
    while (token != NULL && strlen(token) > 0) {
        char ip_str[INET_ADDRSTRLEN];
        int port, seq;

        // Formato: IPaddress:lnkport#seqnumber
        if (sscanf(token, "%[^:]:%d#%d", ip_str, &port, &seq) == 3) {
            if (*list_size < MAX_NEIGHBORS * 2) { // Usar um limite razoável
                strcpy(peers_list[*list_size].ip_address, ip_str);
                peers_list[*list_size].tcp_port = port;
                peers_list[*list_size].seq_number = seq;
                (*list_size)++;
            } else {
                fprintf(stderr, "Aviso: Lista de peers truncada devido ao limite de buffer.\n");
                break;
            }
        } else {
            fprintf(stderr, "Aviso: Linha de peer com formato inválido: %s\n", token);
        }
        token = strtok(NULL, "\n");
    }

    printf("Lista de Peers recebida. Total de peers: %d\n", *list_size);
    return 0;
}

// =============================================================================
// FUNÇÕES DE PROTOCOLO COM OUTROS PEERS (TCP) - Stubs
// =============================================================================

// Stubs para as funções TCP que serão implementadas na próxima fase
int connect_to_peer(PeerState *state, const char *ip, int port, int own_seq_number) {
    int fd;
    struct sockaddr_in serv_addr;
    char buffer[MAX_MSG_SIZE];
    char message[MAX_MSG_SIZE];

    // 1. Criar socket TCP
    if ((fd = socket(AF_INET, SOCK_STREAM, 0)) < 0) {
        perror("Erro ao criar socket TCP para conexão");
        return -1;
    }

    // 2. Configurar endereço do servidor
    memset(&serv_addr, 0, sizeof(serv_addr));
    serv_addr.sin_family = AF_INET;
    serv_addr.sin_port = htons(port);
    if (inet_pton(AF_INET, ip, &serv_addr.sin_addr) <= 0) {
        fprintf(stderr, "Endereço IP inválido para conexão: %s\n", ip);
        close(fd);
        return -1;
    }

    // 3. Conectar
    if (connect(fd, (struct sockaddr *)&serv_addr, sizeof(serv_addr)) < 0) {
        perror("Erro ao conectar ao peer");
        close(fd);
        return -1;
    }

    // 4. Enviar comando LNK
    snprintf(message, MAX_MSG_SIZE, "LNK %d\n", own_seq_number);
    if (write(fd, message, strlen(message)) < 0) {
        perror("Erro ao enviar LNK");
        close(fd);
        return -1;
    }

    // 5. Esperar pela resposta CNF (com timeout)
    fd_set read_set;
    struct timeval timeout;
    FD_ZERO(&read_set);
    FD_SET(fd, &read_set);
    timeout.tv_sec = 5;
    timeout.tv_usec = 0;

    int activity = select(fd + 1, &read_set, NULL, NULL, &timeout);
    if (activity <= 0) {
        if (activity == 0) fprintf(stderr, "Timeout: Peer %s:%d não respondeu com CNF.\n", ip, port);
        else perror("Erro no select ao esperar por CNF");
        close(fd);
        return -1;
    }

    ssize_t bytes_read = read(fd, buffer, MAX_MSG_SIZE - 1);
    if (bytes_read <= 0) {
        fprintf(stderr, "Conexão fechada pelo peer %s:%d antes de enviar CNF.\n", ip, port);
        close(fd);
        return -1;
    }
    buffer[bytes_read] = '\0';

    // 6. Verificar resposta
    if (strncmp(buffer, "CNF", 3) == 0) {
        printf("Conexão LNK com %s:%d confirmada (CNF recebido).\n", ip, port);
        return fd; // Sucesso, retorna o file descriptor
    } else {
        fprintf(stderr, "Resposta inesperada de %s:%d: %s", ip, port, buffer);
        close(fd);
        return -1;
    }
}

void handle_new_tcp_connection(PeerState *state) {
    struct sockaddr_in client_addr;
    socklen_t len = sizeof(client_addr);
    int new_fd = accept(state->tcp_listen_fd, (struct sockaddr*)&client_addr, &len);

    if (new_fd == -1) {
        perror("Erro ao aceitar nova conexão TCP");
        return;
    }

    char client_ip[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &client_addr.sin_addr, client_ip, INET_ADDRSTRLEN);
    int client_port = ntohs(client_addr.sin_port);

    printf("Nova conexão TCP recebida de %s:%d. FD: %d\n", client_ip, client_port, new_fd);

    // Ler o comando LNK/FRC do novo peer
    char buffer[MAX_MSG_SIZE];
    ssize_t bytes_read = read(new_fd, buffer, MAX_MSG_SIZE - 1);
    if (bytes_read <= 0) {
        fprintf(stderr, "Conexão fechada por %s:%d antes de enviar comando.\n", client_ip, client_port);
        close(new_fd);
        return;
    }
    buffer[bytes_read] = '\0';

    char command[10];
    int peer_seq_number;
    if (sscanf(buffer, "%s %d", command, &peer_seq_number) != 2) {
        fprintf(stderr, "Comando inválido de %s:%d: %s", client_ip, client_port, buffer);
        close(new_fd);
        return;
    }

    if (strcmp(command, "LNK") == 0) {
        if (state->num_internal < state->max_neighbors) {
            printf("Aceitando conexão LNK de peer com Seq %d.\n", peer_seq_number);
            if (write(new_fd, "CNF\n", 4) < 0) {
                perror("Erro ao enviar CNF");
                close(new_fd);
                return;
            }
            // Adicionar como vizinho INTERNO
            add_neighbor(state, new_fd, client_ip, client_port, peer_seq_number, 1);
        } else {
            printf("Rejeitando conexão LNK de peer com Seq %d (limite de vizinhos internos atingido).\n", peer_seq_number);
            close(new_fd);
        }
    } else if (strcmp(command, "FRC") == 0) {
        // TODO: Implementar lógica FRC
        printf("Comando FRC recebido de peer com Seq %d. Lógica ainda não implementada.\n", peer_seq_number);
        close(new_fd);
    } else {
        fprintf(stderr, "Comando TCP desconhecido de %s:%d: %s", client_ip, client_port, command);
        close(new_fd);
    }
}

void handle_neighbor_data(PeerState *state, int fd) {
    char buffer[MAX_MSG_SIZE];
    ssize_t bytes_read = read(fd, buffer, MAX_MSG_SIZE - 1);

    if (bytes_read <= 0) {
        if (bytes_read == 0) {
            printf("Vizinho no FD %d fechou a conexão.\n", fd);
        } else {
            perror("Erro de leitura do vizinho");
        }
        remove_neighbor_by_fd(state, fd);
        return;
    }

    buffer[bytes_read] = '\0';
    printf("Dados recebidos do vizinho FD %d: %s", fd, buffer);

    // Lógica de protocolo de pesquisa (QRY, FND, NOTFND)
    char command[MAX_MSG_SIZE];
    char identifier[MAX_MSG_SIZE];
    int hopcount;
    char response_msg[MAX_MSG_SIZE];

    // Tenta ler QRY identifier hopcount
    if (sscanf(buffer, "%s %s %d", command, identifier, &hopcount) == 3) {
        if (strcmp(command, "QRY") == 0) {
            printf("Recebido QRY para '%s' com HC %d\n", identifier, hopcount);

            // 1. Verificar se o peer conhece o identificador
            int found = 0;
            for (int i = 0; i < state->num_identifiers; i++) {
                if (strcmp(state->identifiers[i], identifier) == 0) {
                    found = 1;
                    break;
                }
            }

            if (found) {
                // Responde com FND
                snprintf(response_msg, MAX_MSG_SIZE, "FND %s\n", identifier);
                write(fd, response_msg, strlen(response_msg));
                printf("Respondendo FND para '%s'\n", identifier);
            } else if (hopcount > 1) {
                // 2. Se não conhece e hopcount > 1, reencaminha para vizinhos
                int new_hopcount = hopcount - 1;
                printf("Reencaminhando QRY para vizinhos com HC %d...\n", new_hopcount);

                // Enviar QRY para todos os vizinhos, exceto o que enviou (fd)
                for (int i = 0; i < state->num_internal; i++) {
                    if (state->internal_neighbors[i].socket_fd != fd) {
                        send_query_to_neighbor(state->internal_neighbors[i].socket_fd, identifier, new_hopcount);
                    }
                }
                for (int i = 0; i < state->num_external; i++) {
                    if (state->external_neighbors[i].socket_fd != fd) {
                        send_query_to_neighbor(state->external_neighbors[i].socket_fd, identifier, new_hopcount);
                    }
                }
                // Nota: A resposta NOTFND/FND para o peer original (fd) deve ser tratada
                // por um mecanismo de rastreamento de consultas, que é complexo.
                // Por simplicidade, neste mini-projeto, o peer intermediário não espera
                // a resposta dos seus vizinhos para responder ao peer original.
                // O peer original (que iniciou a pesquisa) é que espera as respostas.
                // O protocolo especifica: "Os peers intermédios usados na pesquisa não guardam conhecimento do indentificador."
                // Vamos assumir que o peer original espera por um timeout ou por todas as respostas.
                // Aqui, o peer intermediário apenas reencaminha.
            } else {
                // 3. Se não conhece e hopcount = 1, responde NOTFND
                snprintf(response_msg, MAX_MSG_SIZE, "NOTFND %s\n", identifier);
                write(fd, response_msg, strlen(response_msg));
                printf("Respondendo NOTFND para '%s' (HC esgotado)\n", identifier);
            }
        }
    }
    // Tenta ler FND identifier ou NOTFND identifier
    else if (sscanf(buffer, "%s %s", command, identifier) == 2) {
        if (strcmp(command, "FND") == 0) {
            printf("Recebido FND para '%s'. Adicionando à lista de identificadores.\n", identifier);
            command_post(state, identifier); // Adiciona o identificador
        } else if (strcmp(command, "NOTFND") == 0) {
            printf("Recebido NOTFND para '%s'.\n", identifier);
            // Nenhuma ação necessária, apenas para fins de log
        }
    } else {
        fprintf(stderr, "Comando TCP desconhecido ou mal formatado de FD %d: %s", fd, buffer);
    }
}

void add_neighbor(PeerState *state, int fd, const char *ip, int port, int seq_number, int is_internal) {
    PeerNeighbor *list = is_internal ? state->internal_neighbors : state->external_neighbors;
    int *num = is_internal ? &state->num_internal : &state->num_external;
    int max = state->max_neighbors;

    if (*num >= max) {
        fprintf(stderr, "Erro: Tentativa de adicionar vizinho, mas o limite (%d) foi atingido.\n", max);
        close(fd);
        return;
    }

    list[*num].socket_fd = fd;
    list[*num].seq_number = seq_number;
    list[*num].tcp_port = port;
    list[*num].is_internal = is_internal;
    strcpy(list[*num].ip_address, ip);
    (*num)++;

    printf("Vizinho adicionado (FD: %d, Seq: %d, Tipo: %s). Total %s: %d\n",
           fd, seq_number, is_internal ? "Interno" : "Externo", is_internal ? "Internos" : "Externos", *num);
}

void remove_neighbor_by_fd(PeerState *state, int fd) {
    int found = 0;
    // 1. Lista Interna
    for (int i = 0; i < state->num_internal; i++) {
        if (state->internal_neighbors[i].socket_fd == fd) {
            printf("Vizinho interno (Seq: %d) no FD %d removido.\n", state->internal_neighbors[i].seq_number, fd);
            state->internal_neighbors[i] = state->internal_neighbors[state->num_internal - 1];
            state->num_internal--;
            found = 1;
            break;
        }
    }

    // 2. Lista Externa
    if (!found) {
        for (int i = 0; i < state->num_external; i++) {
            if (state->external_neighbors[i].socket_fd == fd) {
                printf("Vizinho externo (Seq: %d) no FD %d removido.\n", state->external_neighbors[i].seq_number, fd);
                state->external_neighbors[i] = state->external_neighbors[state->num_external - 1];
                state->num_external--;
                found = 1;
                // Se a remoção da ligação deixar o peer sem vizinhos externos...
                if (state->num_external == 0 && state->is_joined) {
                    printf("Aviso: Sem vizinhos externos. Tentando restabelecer conexões...\n");
                    // A lógica de reconexão é complexa e será chamada a partir daqui
                    // command_join(state); // Reutilizar a lógica de join pode ser uma opção
                }
                break;
            }
        }
    }

    if (found) {
        close(fd);
    } else {
        printf("Aviso: Tentativa de remover FD %d, mas não foi encontrado nas listas de vizinhos.\n", fd);
    }
}

// =============================================================================
// FUNÇÕES DE INTERFACE DE USUÁRIO - Stubs
// =============================================================================

/**
 * @brief Processa comandos da linha de comando (stdin).
 */
void handle_user_input(PeerState *state) {
    char line[MAX_MSG_SIZE];
    if (fgets(line, MAX_MSG_SIZE, stdin) == NULL) {
        // EOF (Ctrl+D)
        command_exit(state);
        return;
    }

    // Remover newline
    line[strcspn(line, "\n")] = 0;

    char command[MAX_MSG_SIZE];
    char arg1[MAX_MSG_SIZE];
    int arg_int;

    if (sscanf(line, "%s %s", command, arg1) == 2) {
        if (strcmp(command, "release") == 0) {
            if (sscanf(arg1, "%d", &arg_int) == 1) {
                command_release(state, arg_int);
            } else {
                fprintf(stderr, "Uso: release <seqnumber>\n");
            }
        } else if (strcmp(command, "post") == 0) {
            command_post(state, arg1);
        } else if (strcmp(command, "search") == 0) {
            command_search(state, arg1);
        } else if (strcmp(command, "unpost") == 0) {
            command_unpost(state, arg1);
        } else {
            fprintf(stderr, "Comando desconhecido: %s\n", command);
        }
    } else if (sscanf(line, "%s", command) == 1) {
        if (strcmp(command, "join") == 0) {
            command_join(state);
        } else if (strcmp(command, "leave") == 0) {
            command_leave(state);
        } else if (strcmp(command, "show") == 0) {
            // O comando completo é "show neighbors"
            // O usuário pode ter digitado apenas "show"
            fprintf(stderr, "Comando incompleto. Uso: show neighbors\n");
        } else if (strcmp(command, "show neighbors") == 0) {
            command_show_neighbors(state);
        } else if (strcmp(command, "list") == 0) {
            // O comando completo é "list identifiers"
            fprintf(stderr, "Comando incompleto. Uso: list identifiers\n");
        } else if (strcmp(command, "list identifiers") == 0) {
            command_list_identifiers(state);
        } else if (strcmp(command, "exit") == 0) {
            command_exit(state);
        } else {
            fprintf(stderr, "Comando desconhecido: %s\n", command);
        }
    } else if (strlen(line) > 0) {
        fprintf(stderr, "Comando inválido.\n");
    }
}

// Implementa o comando 'join'
void command_join(PeerState *state) {
    if (state->is_joined) {
        printf("Peer já está na rede (Seq: %d).\n", state->seq_number);
        return;
    }

    // 1. Registra o peer no servidor de peers (REG)
    if (register_peer(state) != 0) {
        fprintf(stderr, "Falha ao aderir à rede: Erro no registo.\n");
        return;
    }

    // 2. Solicita a lista de todos os peers (PEERS)
    PeerNeighbor all_peers[MAX_NEIGHBORS * 2];
    int num_all_peers = 0;
    if (get_peers_list(state, all_peers, &num_all_peers) != 0) {
        fprintf(stderr, "Aviso: Falha ao obter lista de peers. Continuando...\n");
    }

    // 3. Tenta estabelecer ligações com um máximo de N+ outros peers
    int connections_attempted = 0;
    int connections_established = 0;

    for (int i = 0; i < num_all_peers && connections_established < state->max_neighbors; i++) {
        // Não tentar conectar consigo mesmo
        if (all_peers[i].seq_number == state->seq_number) continue;

        // Apenas tentar ligar a peers com número de sequência INFERIOR ao nosso
        if (all_peers[i].seq_number < state->seq_number) {
            connections_attempted++;
            printf("Tentando conectar ao peer %s:%d (Seq: %d)...\n",
                   all_peers[i].ip_address, all_peers[i].tcp_port, all_peers[i].seq_number);

            // connect_to_peer será implementado na próxima fase para enviar LNK
            int fd = connect_to_peer(state, all_peers[i].ip_address, all_peers[i].tcp_port, state->seq_number);

            if (fd != -1) {
                // Se a conexão for bem-sucedida, o vizinho é adicionado como EXTERNO
                add_neighbor(state, fd, all_peers[i].ip_address, all_peers[i].tcp_port, all_peers[i].seq_number, 0);
                connections_established++;
            }
        }
    }

    if (connections_established > 0) {
        printf("Adesão à rede concluída. %d/%d conexões externas estabelecidas.\n",
               connections_established, state->max_neighbors);
    } else if (state->seq_number == 1) {
        printf("Adesão à rede concluída. Primeiro peer na rede.\n");
    } else {
        printf("Adesão à rede concluída, mas não foi possível estabelecer nenhuma conexão externa.\n");
    }
}

// Implementa o comando 'leave'
void command_leave(PeerState *state) {
    if (!state->is_joined) {
        printf("Peer não está na rede.\n");
        return;
    }

    printf("A abandonar a rede...\n");

    // 1. Fecha todas as ligações com os vizinhos
    // É necessário iterar de trás para frente para evitar problemas com a remoção
    for (int i = state->num_internal - 1; i >= 0; i--) {
        close(state->internal_neighbors[i].socket_fd);
        remove_neighbor_by_fd(state, state->internal_neighbors[i].socket_fd);
    }
    for (int i = state->num_external - 1; i >= 0; i--) {
        close(state->external_neighbors[i].socket_fd);
        remove_neighbor_by_fd(state, state->external_neighbors[i].socket_fd);
    }

    // 2. Retira o registo do servidor de peers (UNR)
    if (unregister_peer(state) == 0) {
        printf("Abandono da rede concluído.\n");
    } else {
        fprintf(stderr, "Aviso: Falha ao desregistar do Servidor de Peers.\n");
    }
}

// Implementa o comando 'show neighbors'
void command_show_neighbors(PeerState *state) {
    printf("--- Vizinhos ---\n");
    printf("Vizinhos Internos (N-): %d/%d\n", state->num_internal, state->max_neighbors);
    for (int i = 0; i < state->num_internal; i++) {
        printf("  [I] Seq: %d, IP: %s, Porta: %d, FD: %d\n",
               state->internal_neighbors[i].seq_number,
               state->internal_neighbors[i].ip_address,
               state->internal_neighbors[i].tcp_port,
               state->internal_neighbors[i].socket_fd);
    }

    printf("Vizinhos Externos (N+): %d/%d\n", state->num_external, state->max_neighbors);
    for (int i = 0; i < state->num_external; i++) {
        printf("  [E] Seq: %d, IP: %s, Porta: %d, FD: %d\n",
               state->external_neighbors[i].seq_number,
               state->external_neighbors[i].ip_address,
               state->external_neighbors[i].tcp_port,
               state->external_neighbors[i].socket_fd);
    }
    printf("----------------\n");
}

// Implementa o comando 'release seqnumber'
void command_release(PeerState *state, int seq_number) {
    if (!state->is_joined) {
        printf("Erro: Peer não está na rede.\n");
        return;
    }

    // Procurar o vizinho interno pelo número de sequência
    for (int i = 0; i < state->num_internal; i++) {
        if (state->internal_neighbors[i].seq_number == seq_number) {
            int fd_to_close = state->internal_neighbors[i].socket_fd;
            printf("Removendo ligação com vizinho interno Seq: %d (FD: %d).\n", seq_number, fd_to_close);
            
            // Fechar a conexão TCP. O handle_neighbor_data (ou a próxima iteração do select)
            // irá detectar o fecho e chamar remove_neighbor_by_fd.
            // No entanto, para garantir a remoção imediata, chamamos explicitamente:
            remove_neighbor_by_fd(state, fd_to_close);
            return;
        }
    }

    printf("Erro: Vizinho interno com Seq %d não encontrado.\n", seq_number);
}

// Implementa o comando 'list identifiers'
void command_list_identifiers(PeerState *state) {
    printf("--- Identificadores Conhecidos (%d) ---\n", state->num_identifiers);
    for (int i = 0; i < state->num_identifiers; i++) {
        printf("  - %s\n", state->identifiers[i]);
    }
    printf("--------------------------------------\n");
}

// Implementa o comando 'post identifier'
void command_post(PeerState *state, const char *identifier) {
    if (state->num_identifiers >= MAX_IDENTIFIERS) {
        fprintf(stderr, "Erro: Limite máximo de identificadores atingido.\n");
        return;
    }
    // Verificar se já existe
    for (int i = 0; i < state->num_identifiers; i++) {
        if (strcmp(state->identifiers[i], identifier) == 0) {
            printf("Identificador '%s' já está na lista.\n", identifier);
            return;
        }
    }
    // Adicionar
    strcpy(state->identifiers[state->num_identifiers], identifier);
    state->num_identifiers++;
    printf("Identificador '%s' adicionado.\n", identifier);
}

// Implementa o comando 'search identifier'
void send_query_to_neighbor(int fd, const char *identifier, int hopcount) {
    char message[MAX_MSG_SIZE];
    snprintf(message, MAX_MSG_SIZE, "QRY %s %d\n", identifier, hopcount);
    if (write(fd, message, strlen(message)) < 0) {
        perror("Erro ao enviar QRY");
    }
}

void command_search(PeerState *state, const char *identifier) {
    if (!state->is_joined) {
        printf("Erro: Peer não está na rede. Use 'join' primeiro.\n");
        return;
    }

    // 1. Verificar se o peer já conhece o identificador
    for (int i = 0; i < state->num_identifiers; i++) {
        if (strcmp(state->identifiers[i], identifier) == 0) {
            printf("Identificador '%s' já é conhecido localmente.\n", identifier);
            return;
        }
    }

    printf("Pesquisando identificador '%s' na rede (HC inicial: %d)...\n", identifier, state->max_hopcount);

    // 2. Interrogar cada vizinho
    int total_neighbors = state->num_internal + state->num_external;
    if (total_neighbors == 0) {
        printf("Nenhum vizinho para interrogar. Identificador não encontrado.\n");
        return;
    }

    // Usar o max_hopcount configurado
    int hopcount = state->max_hopcount;

    // Enviar QRY para todos os vizinhos
    for (int i = 0; i < state->num_internal; i++) {
        send_query_to_neighbor(state->internal_neighbors[i].socket_fd, identifier, hopcount);
    }
    for (int i = 0; i < state->num_external; i++) {
        send_query_to_neighbor(state->external_neighbors[i].socket_fd, identifier, hopcount);
    }

    printf("QRY enviado para %d vizinhos. Aguardando respostas...\n", total_neighbors);
    // A resposta será tratada assincronamente em handle_neighbor_data
}

// Implementa o comando 'unpost identifier'
void command_unpost(PeerState *state, const char *identifier) {
    for (int i = 0; i < state->num_identifiers; i++) {
        if (strcmp(state->identifiers[i], identifier) == 0) {
            // Mover o último elemento para a posição do elemento removido
            if (i != state->num_identifiers - 1) {
                strcpy(state->identifiers[i], state->identifiers[state->num_identifiers - 1]);
            }
            state->num_identifiers--;
            printf("Identificador '%s' removido.\n", identifier);
            return;
        }
    }
    printf("Identificador '%s' não encontrado na lista.\n", identifier);
}

// Implementa o comando 'exit'
void command_exit(PeerState *state) {
    command_leave(state);
    printf("Fechando a aplicação...\n");
    if (state->udp_sock_fd != -1) close(state->udp_sock_fd);
    if (state->tcp_listen_fd != -1) close(state->tcp_listen_fd);
    running = 0; // Sai do main_loop
}

// =============================================================================
// FUNÇÃO PRINCIPAL
// =============================================================================

int main(int argc, char *argv[]) {
    PeerState state;

    // 1. Inicialização do estado e parsing de argumentos
    initialize_peer_state(&state, argc, argv);

    // 2. Configuração dos sockets
    if (setup_udp_socket(&state) == -1) {
        return EXIT_FAILURE;
    }
    if (setup_tcp_listener(&state) == -1) {
        return EXIT_FAILURE;
    }

    // 3. Loop principal de I/O multiplexado
    main_loop(&state);

    return EXIT_SUCCESS;
}
