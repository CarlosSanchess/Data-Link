#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define FTP_PORT 21
#define MAX_BUFFER 1024

char response_buffer[MAX_BUFFER];

void extract_url_components(char *url, char *username, char *password, char *hostname, char *filepath) {
    if (strncmp(url, "ftp://", 6) == 0) {
        url += 6;
    }

    if (strchr(url, '@') != NULL) {
        sscanf(url, "%[^:]:%[^@]@%[^/]/%s", username, password, hostname, filepath);
    } else {
        strcpy(username, "anonymous");
        strcpy(password, "password@example.com");
        sscanf(url, "%[^/]/%s", hostname, filepath);
    }
}

void read_server_response(int socket_fd, char *buffer) {
    char *temp_buffer = buffer;
    do {
        unsigned char received_char;
        while (read(socket_fd, &received_char, 1) > 0) {
            *buffer++ = received_char;
            if (received_char == '\n') break;
        }
        *buffer = '\0';
        buffer = temp_buffer;
    } while (temp_buffer[3] == '-');
}

void send_command(int socket_fd, const char *command) {
    if (write(socket_fd, command, strlen(command)) < 0) {
        perror("Error sending command");
        exit(EXIT_FAILURE);
    }
}

void ftp_login(int socket_fd, const char *username, const char *password) {
    char response_buffer[1024];  
    int attempts = 0;

    send_command(socket_fd, "USER ");
    send_command(socket_fd, username);
    send_command(socket_fd, "\n");
    read_server_response(socket_fd, response_buffer);

    if (response_buffer[0] == '3') {
        send_command(socket_fd, "PASS ");
        send_command(socket_fd, password);
        send_command(socket_fd, "\n");
        read_server_response(socket_fd, response_buffer);

        while (response_buffer[0] != '2') {
            if (response_buffer[0] == '3') {
                printf("Further authentication required. Handling challenge...\n");
            } else {
                fprintf(stderr, "Login error: %s\n", response_buffer);
                exit(EXIT_FAILURE);
            }

            read_server_response(socket_fd, response_buffer);
        }

        printf("Login successful.\n");
    } else if (response_buffer[0] == '2') {
        printf("Logged in successfully (no password required).\n");
    } else {
        fprintf(stderr, "Login error: invalid username.\n");
        exit(EXIT_FAILURE);
    }
}

void extract_ip_and_port(const char *response, char *ip_address, int *port) {
    const char *start = strchr(response, '(') + 1;
    const char *end = strchr(start, ')');
    char data[MAX_BUFFER];
    strncpy(data, start, end - start);
    data[end - start] = '\0';

    int ip_part[4], port_high, port_low;
    sscanf(data, "%d,%d,%d,%d,%d,%d", &ip_part[0], &ip_part[1], &ip_part[2], &ip_part[3], &port_high, &port_low);
    sprintf(ip_address, "%d.%d.%d.%d", ip_part[0], ip_part[1], ip_part[2], ip_part[3]);
    *port = port_high * 256 + port_low;
}

void enter_passive_mode(int control_socket, char *ip_address, int *port) {
    send_command(control_socket, "PASV\n");
    read_server_response(control_socket, response_buffer);

    if (response_buffer[0] != '2') {
        fprintf(stderr, "Failed to enter passive mode.\n");
        exit(EXIT_FAILURE);
    }

    extract_ip_and_port(response_buffer, ip_address, port);
    printf("Passive mode activated. Server address: %s:%d\n", ip_address, *port);
}

int connect_to_server(const char *ip_address, int port) {
    int sockfd;
    struct sockaddr_in server_address;

    memset(&server_address, 0, sizeof(server_address));
    server_address.sin_family = AF_INET;
    server_address.sin_addr.s_addr = inet_addr(ip_address);
    server_address.sin_port = htons(port);

    if ((sockfd = socket(AF_INET, SOCK_STREAM, 0)) < 0) {
        perror("Socket creation failed");
        exit(EXIT_FAILURE);
    }

    if (connect(sockfd, (struct sockaddr *)&server_address, sizeof(server_address)) < 0) {
        perror("Connection failed");
        exit(EXIT_FAILURE);
    }

    return sockfd;
}

void request_file(int control_socket, const char *file_path) {
    send_command(control_socket, "RETR ");
    send_command(control_socket, file_path);
    send_command(control_socket, "\n");
    read_server_response(control_socket, response_buffer);

    if (response_buffer[0] != '1') {
        fprintf(stderr, "Error requesting file.\n");
        exit(EXIT_FAILURE);
    }

    printf("File request accepted for: %s\n", file_path);
}

void download_file(int data_socket, const char *file_path) {
    FILE *file = fopen(basename((char *)file_path), "wb");
    if (!file) {
        perror("File open error");
        exit(EXIT_FAILURE);
    }

    printf("Downloading file...\n");

    char file_buffer[1];
    while (read(data_socket, file_buffer, 1) > 0) {
        if (fwrite(file_buffer, 1, 1, file) < 0) {
            perror("File write error");
            exit(EXIT_FAILURE);
        }
    }

    fclose(file);
    printf("File downloaded successfully.\n");
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "Usage: %s ftp://[<user>:<password>@]<host>/<path>\n", argv[0]);
        return EXIT_FAILURE;
    }

    char username[50], password[50], hostname[50], filepath[50];
    extract_url_components(argv[1], username, password, hostname, filepath);

    struct hostent *host_entry = gethostbyname(hostname);
    if (!host_entry) {
        herror("Host resolution failed");
        return EXIT_FAILURE;
    }

    char server_ip[16];
    inet_ntop(AF_INET, host_entry->h_addr, server_ip, sizeof(server_ip));

    int control_socket = connect_to_server(server_ip, FTP_PORT);
    read_server_response(control_socket, response_buffer);

    if (response_buffer[0] != '2') {
        fprintf(stderr, "Server rejected connection.\n");
        return EXIT_FAILURE;
    }

    printf("Connected to FTP server.\n");

    ftp_login(control_socket, username, password);

    char data_ip[16];
    int data_port;
    enter_passive_mode(control_socket, data_ip, &data_port);

    int data_socket = connect_to_server(data_ip, data_port);

    request_file(control_socket, filepath);
    download_file(data_socket, filepath);

    close(data_socket);
    close(control_socket);

    return EXIT_SUCCESS;
}
