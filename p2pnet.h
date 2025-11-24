#ifndef P2PNET_H
#define P2PNET_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <errno.h>
#include <sys/select.h>

// =============================================================================
// CONSTANTES GLOBAIS
// =============================================================================

#define MAX_MSG_SIZE 1024
#define DEFAULT_PRPORT 58000
#define DEFAULT_ADDR "192.168.56.21"
#define MAX_IDENTIFIERS 100
#define MAX_NEIGHBORS 10 // Valor placeholder, será definido por 'neigh'

// =============================================================================
// ESTRUTURAS DE DADOS
// =============================================================================

/**
 * @brief Estrutura para representar um peer na rede.
 */
typedef struct {
    char ip_address[INET_ADDRSTRLEN];
    int tcp_port;
    int seq_number;
    int is_internal; // 1 se for vizinho interno (aceitou a conexão), 0 se for externo (iniciou a conexão)
    int socket_fd;   // File descriptor da conexão TCP com este vizinho
} PeerNeighbor;

/**
 * @brief Estrutura para armazenar o estado global do peer local.
 */
typedef struct {
    // Configurações de inicialização
    char pr_addr[INET_ADDRSTRLEN]; // Endereço IP do servidor de peers
    int pr_port;                   // Porta UDP do servidor de peers
    int lnk_port;                  // Porta TCP de escuta do peer local
    int max_neighbors;             // N+ e N- (valor de 'neigh')
    int max_hopcount;              // Valor de 'hc'

    // Estado do peer
    int seq_number;                // Número de sequência atribuído pelo servidor de peers
    int is_joined;                 // 1 se estiver na rede, 0 caso contrário
    
    // Vizinhos
    PeerNeighbor internal_neighbors[MAX_NEIGHBORS]; // Vizinhos internos (N-)
    int num_internal;
    PeerNeighbor external_neighbors[MAX_NEIGHBORS]; // Vizinhos externos (N+)
    int num_external;

    // Identificadores
    char identifiers[MAX_IDENTIFIERS][MAX_MSG_SIZE];
    int num_identifiers;

    // File Descriptors para select()
    int udp_sock_fd;               // Socket UDP para comunicação com o servidor de peers
    int tcp_listen_fd;             // Socket TCP de escuta para novas conexões
    fd_set read_fds;               // Conjunto de descritores de leitura para select()
    int max_fd;                    // Maior file descriptor para select()

} PeerState;

// =============================================================================
// FUNÇÕES DE UTILIDADE
// =============================================================================

// Inicializa o estado do peer com os valores padrão e argumentos de linha de comando
void initialize_peer_state(PeerState *state, int argc, char *argv[]);

// Configura o socket UDP para comunicação com o servidor de peers
int setup_udp_socket(PeerState *state);

// Configura o socket TCP de escuta para aceitar novas conexões de peers
int setup_tcp_listener(PeerState *state);

// Função principal de multiplexagem de I/O (select)
void main_loop(PeerState *state);

// =============================================================================
// FUNÇÕES DE PROTOCOLO COM SERVIDOR DE PEERS (UDP)
// =============================================================================

// Envia REG para o servidor de peers
int register_peer(PeerState *state);

// Envia UNR para o servidor de peers
int unregister_peer(PeerState *state);

// Envia PEERS para o servidor de peers e recebe a lista
int get_peers_list(PeerState *state, PeerNeighbor *peers_list, int *list_size);

// =============================================================================
// FUNÇÕES DE PROTOCOLO COM OUTROS PEERS (TCP)
// =============================================================================

// Tenta estabelecer uma conexão TCP com um peer (atua como cliente)
int connect_to_peer(PeerState *state, const char *ip, int port, int seq_number);

// Lida com uma nova conexão TCP de entrada (atua como servidor)
void handle_new_tcp_connection(PeerState *state);

// Lida com dados recebidos de um vizinho existente
void handle_neighbor_data(PeerState *state, int fd);

// Adiciona um vizinho à lista (interno ou externo)
void add_neighbor(PeerState *state, int fd, const char *ip, int port, int seq_number, int is_internal);

// Remove um vizinho pelo file descriptor
void remove_neighbor_by_fd(PeerState *state, int fd);

// =============================================================================
// FUNÇÕES DE INTERFACE DE USUÁRIO
// =============================================================================

// Processa comandos da linha de comando (stdin)
void handle_user_input(PeerState *state);

// Implementa o comando 'join'
void command_join(PeerState *state);

// Implementa o comando 'leave'
void command_leave(PeerState *state);

// Implementa o comando 'show neighbors'
void command_show_neighbors(PeerState *state);

// Implementa o comando 'release seqnumber'
void command_release(PeerState *state, int seq_number);

// Implementa o comando 'list identifiers'
void command_list_identifiers(PeerState *state);

// Implementa o comando 'post identifier'
void command_post(PeerState *state, const char *identifier);

// Implementa o comando 'search identifier'
void command_search(PeerState *state, const char *identifier);

// Implementa o comando 'unpost identifier'
void command_unpost(PeerState *state, const char *identifier);

// Implementa o comando 'exit'
void command_exit(PeerState *state);

#endif // P2PNET_H
