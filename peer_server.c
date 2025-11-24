#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <time.h>

#define SERVER_PORT 58000
#define MAX_PEERS 100
#define MAX_MSG_SIZE 1024

// Estrutura para armazenar informações de um peer
typedef struct {
    char ip_address[INET_ADDRSTRLEN];
    int tcp_port;
    int seq_number;
    time_t last_seen; // Para futura manutenção de peers inativos
} PeerInfo;

// Estrutura para o estado do servidor
typedef struct {
    PeerInfo peers[MAX_PEERS];
    int num_peers;
    int next_seq_number;
} ServerState;

ServerState server_state = {
    .num_peers = 0,
    .next_seq_number = 1
};

/**
 * @brief Encontra um peer pelo número de sequência.
 * @return Índice do peer ou -1 se não encontrado.
 */
int find_peer_by_seq(int seq_number) {
    for (int i = 0; i < server_state.num_peers; i++) {
        if (server_state.peers[i].seq_number == seq_number) {
            return i;
        }
    }
    return -1;
}

/**
 * @brief Encontra um peer pelo endereço IP e porta TCP.
 * @return Índice do peer ou -1 se não encontrado.
 */
int find_peer_by_addr(const char *ip, int port) {
    for (int i = 0; i < server_state.num_peers; i++) {
        if (strcmp(server_state.peers[i].ip_address, ip) == 0 &&
            server_state.peers[i].tcp_port == port) {
            return i;
        }
    }
    return -1;
}

/**
 * @brief Processa o comando REG.
 * @param client_ip Endereço IP do cliente.
 * @param tcp_port Porta TCP do cliente.
 * @param response Buffer para a resposta.
 */
void handle_reg(const char *client_ip, int tcp_port, char *response) {
    // 1. Verificar se o peer já está registrado
    int index = find_peer_by_addr(client_ip, tcp_port);
    if (index != -1) {
        // Já registrado, retorna o número de sequência existente
        snprintf(response, MAX_MSG_SIZE, "SQN %d\n", server_state.peers[index].seq_number);
        printf("REG (Re-registo): %s:%d -> SQN %d\n", client_ip, tcp_port, server_state.peers[index].seq_number);
        server_state.peers[index].last_seen = time(NULL);
        return;
    }

    // 2. Verificar limite de peers
    if (server_state.num_peers >= MAX_PEERS) {
        strcpy(response, "NOK\n");
        printf("REG (Falha): %s:%d -> NOK (Limite atingido)\n", client_ip, tcp_port);
        return;
    }

    // 3. Registrar novo peer
    PeerInfo *new_peer = &server_state.peers[server_state.num_peers];
    strcpy(new_peer->ip_address, client_ip);
    new_peer->tcp_port = tcp_port;
    new_peer->seq_number = server_state.next_seq_number;
    new_peer->last_seen = time(NULL);

    server_state.num_peers++;
    server_state.next_seq_number++;

    snprintf(response, MAX_MSG_SIZE, "SQN %d\n", new_peer->seq_number);
    printf("REG (Sucesso): %s:%d -> SQN %d\n", client_ip, tcp_port, new_peer->seq_number);
}

/**
 * @brief Processa o comando UNR.
 * @param seq_number Número de sequência a desregistrar.
 * @param response Buffer para a resposta.
 */
void handle_unr(int seq_number, char *response) {
    int index = find_peer_by_seq(seq_number);

    if (index == -1) {
        strcpy(response, "NOK\n");
        printf("UNR (Falha): Seq %d -> NOK (Não encontrado)\n", seq_number);
        return;
    }

    // Remover o peer, movendo o último peer para a posição do removido
    if (index != server_state.num_peers - 1) {
        server_state.peers[index] = server_state.peers[server_state.num_peers - 1];
    }
    server_state.num_peers--;

    strcpy(response, "OK\n");
    printf("UNR (Sucesso): Seq %d -> OK\n", seq_number);
}

/**
 * @brief Processa o comando PEERS.
 * @param response Buffer para a resposta.
 */
void handle_peers(char *response) {
    char *ptr = response;
    int len = 0;

    // Cabeçalho LST
    len += snprintf(ptr + len, MAX_MSG_SIZE - len, "LST\n");

    // Lista de peers
    for (int i = 0; i < server_state.num_peers; i++) {
        PeerInfo *peer = &server_state.peers[i];
        len += snprintf(ptr + len, MAX_MSG_SIZE - len, "%s:%d#%d\n",
                        peer->ip_address, peer->tcp_port, peer->seq_number);
    }

    // Linha vazia de terminação
    len += snprintf(ptr + len, MAX_MSG_SIZE - len, "\n");

    printf("PEERS (Sucesso): Enviando lista de %d peers.\n", server_state.num_peers);
}

/**
 * @brief Função principal do Servidor de Peers.
 */
int main(int argc, char *argv[]) {
    int sockfd;
    struct sockaddr_in serv_addr, cli_addr;
    socklen_t cli_len = sizeof(cli_addr);
    char buffer[MAX_MSG_SIZE];
    char response[MAX_MSG_SIZE];
    int port = SERVER_PORT;

    if (argc > 1) {
        port = atoi(argv[1]);
        if (port <= 0) {
            fprintf(stderr, "Uso: %s [porta_udp]\n", argv[0]);
            return EXIT_FAILURE;
        }
    }

    // 1. Criação do socket UDP
    if ((sockfd = socket(AF_INET, SOCK_DGRAM, 0)) < 0) {
        perror("Erro ao criar socket");
        return EXIT_FAILURE;
    }

    // 2. Configuração do endereço do servidor
    memset(&serv_addr, 0, sizeof(serv_addr));
    serv_addr.sin_family = AF_INET;
    serv_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    serv_addr.sin_port = htons(port);

    // 3. Bind
    if (bind(sockfd, (const struct sockaddr *)&serv_addr, sizeof(serv_addr)) < 0) {
        perror("Erro ao fazer bind");
        close(sockfd);
        return EXIT_FAILURE;
    }

    printf("Servidor de Peers (UDP) iniciado na porta %d. Aguardando comandos...\n", port);

    while (1) {
        memset(buffer, 0, MAX_MSG_SIZE);
        memset(response, 0, MAX_MSG_SIZE);

        // Receber mensagem
        ssize_t n = recvfrom(sockfd, (char *)buffer, MAX_MSG_SIZE, 0,
                             (struct sockaddr *)&cli_addr, &cli_len);

        if (n < 0) {
            perror("Erro ao receber");
            continue;
        }
        buffer[n] = '\0';

        // Determinar IP e Porta do cliente
        char client_ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &cli_addr.sin_addr, client_ip, INET_ADDRSTRLEN);
        int client_port = ntohs(cli_addr.sin_port);

        // Processar comando
        char command[10];
        int arg1, arg2;

        if (sscanf(buffer, "%s %d", command, &arg1) == 2) {
            if (strcmp(command, "REG") == 0) {
                handle_reg(client_ip, arg1, response); // arg1 é a porta TCP (lnkport)
            } else if (strcmp(command, "UNR") == 0) {
                handle_unr(arg1, response); // arg1 é o seqnumber
            } else {
                strcpy(response, "NOK\n");
            }
        } else if (sscanf(buffer, "%s", command) == 1) {
            if (strcmp(command, "PEERS") == 0) {
                handle_peers(response);
            } else {
                strcpy(response, "NOK\n");
            }
        } else {
            strcpy(response, "NOK\n");
        }

        // Enviar resposta
        if (sendto(sockfd, (const char *)response, strlen(response), 0,
                   (const struct sockaddr *)&cli_addr, cli_len) < 0) {
            perror("Erro ao enviar resposta");
        }
    }

    close(sockfd);
    return EXIT_SUCCESS;
}
