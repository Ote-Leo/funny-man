// This file is distributed under the MIT license.
// See the LICENSE file for details.

/*
  SNOWMAN is currently under active development.
  Features, functionality, and output may change frequently.

  It is created for teaching purposes as part of an HPC (High Performance Computing) course.

  If you encounter any issues feel free to reach out:

  Contact: kmanda@uni-bonn.de.com
*/

#include <mpi.h>
#include <iostream>
#include <vector>
#include <string>
#include <chrono>
#include "raytracer.hpp"
#include "scene.hpp"

#define MASTER 0

int main(int argc, char* argv[]) {
    MPI_Init(&argc, &argv);

    int rank, size;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &size);

    if (argc < 3) {
        if (rank == MASTER) {
            std::cout << "Usage: " << argv[0] << " <image_size> <num_snowmen>\n";
        }
        MPI_Finalize();
        return 1;
    }

    int image_size = std::stoi(argv[1]);
    int num_snowmen = std::stoi(argv[2]);

    // Scene generation and RayTracer setup
    Scene scene;
    scene.generate_snowmen(num_snowmen);

    RayTracer raytracer(image_size, image_size);
    raytracer.set_scene(&scene);

    std::vector<Color> local_pixels;

    // Local Computation Time using std::chrono
    auto compute_start_time = std::chrono::high_resolution_clock::now();
    raytracer.render(rank, size, local_pixels);
    auto compute_end_time = std::chrono::high_resolution_clock::now();

    // Calculate duration in seconds
    std::chrono::duration<double> local_compute_duration = compute_end_time - compute_start_time;
    double local_compute_time = local_compute_duration.count();
    raytracer.render(rank, size, local_pixels);

    const int tile_width = 32;
    const int tile_height = 32;
    int tiles_x = (image_size + tile_width - 1)/tile_width;
    int tiles_y = (image_size + tile_height - 1)/tile_height;

    // Convert local_pixels to local_buf for MPI communication
    std::vector<unsigned char> local_buf(local_pixels.size() * 3);
    for (size_t i = 0; i < local_pixels.size(); ++i) {
        local_buf[3*i + 0] = local_pixels[i].r;
        local_buf[3*i + 1] = local_pixels[i].g;
        local_buf[3*i + 2] = local_pixels[i].b;
    }

    if(rank == MASTER) {
        std::vector<Color> full_image(image_size * image_size);

        std::vector<MPI_Request> requests;
        std::vector<std::vector<unsigned char>> recv_buffers;

        int offset = 0;
        for(int ty = 0; ty < tiles_y; ++ty) {
            for(int tx = 0; tx < tiles_x; ++tx) {
                int tileIndex = ty * tiles_x + tx;
                int owner = tileIndex % size;
                int w = std::min(tile_width, image_size - tx * tile_width);
                int h = std::min(tile_height, image_size - ty * tile_height);

                if(owner == MASTER) {
                    for(int y = 0; y < h; ++y) {
                        for(int x = 0; x < w; ++x) {
                            int i = (ty * tile_height + y) * image_size + (tx * tile_width + x);
                            full_image[i] = local_pixels[offset++];
                        }
                    }
                } else {
                    // Post non-blocking receive
                    recv_buffers.emplace_back(w * h * 3);
                    MPI_Request req;
                    MPI_Irecv(recv_buffers.back().data(), w * h * 3, MPI_UNSIGNED_CHAR,
                              owner, 0, MPI_COMM_WORLD, &req);
                    requests.push_back(req);
                }
            }
        }

        // Wait for all non-blocking receives
        MPI_Waitall(requests.size(), requests.data(), MPI_STATUSES_IGNORE);

        // Copy received tiles into final image
        int buf_idx = 0;
        offset = 0;
        for(int ty = 0; ty < tiles_y;++ty){
            for(int tx = 0; tx < tiles_x;++tx){
                int tileIndex = ty * tiles_x + tx;
                int owner = tileIndex % size;
                int w = std::min(tile_width, image_size - tx * tile_width);
                int h = std::min(tile_height, image_size - ty * tile_height);

                if (owner != MASTER) {
                    int idx = 0;
                    auto &buf = recv_buffers[buf_idx++];
                    for (int y = 0; y < h;++y) {
                        for(int x = 0; x < w;++x) {
                            full_image[(ty * tile_height + y)*image_size + (tx * tile_width + x)] =
                                Color(buf[idx * 3], buf[idx * 3 + 1], buf[idx * 3 + 2]), ++idx;
                        }
                    }
                } else {
                    offset += w * h;
                }
            }
        }

        std::string outputfile = "output.ppm";
        raytracer.save_image(outputfile, full_image);
        std::cout << "Image saved to " << outputfile << "\n";
    } else {
        int offset = 0;
        std::vector<MPI_Request> send_requests;
        for (int ty = 0; ty < tiles_y; ++ty) {
            for (int tx = 0; tx < tiles_x; ++tx) {
                int tileIndex = ty * tiles_x + tx;
                if(tileIndex % size != rank) continue;

                int w = std::min(tile_width, image_size - tx * tile_width);
                int h = std::min(tile_height, image_size - ty * tile_height);

                MPI_Request req;
                MPI_Isend(
                    local_buf.data() + offset * 3,
                    w * h * 3,
                    MPI_UNSIGNED_CHAR,
                    MASTER,
                    0,
                    MPI_COMM_WORLD,
                    &req
                );
                send_requests.push_back(req);
                offset += w * h;
            }
        }

        // Wait for all sends to complete
        MPI_Waitall(send_requests.size(), send_requests.data(), MPI_STATUSES_IGNORE);
    }

    // Reporting Performance Metrics for Computation
    double max_local_compute_time;
    MPI_Reduce(&local_compute_time, &max_local_compute_time, 1, MPI_DOUBLE, MPI_MAX, 0, MPI_COMM_WORLD);

    double min_local_compute_time;
    MPI_Reduce(&local_compute_time, &min_local_compute_time, 1, MPI_DOUBLE, MPI_MIN, 0, MPI_COMM_WORLD);

    double sum_local_compute_time;
    MPI_Reduce(&local_compute_time, &sum_local_compute_time, 1, MPI_DOUBLE, MPI_SUM, 0, MPI_COMM_WORLD);

    if (rank == 0) {
        double avg_local_compute_time = sum_local_compute_time / size;

        std::cout << "\n--- Computational Performance Metrics ---\n";
        std::cout << "Image Size: " << image_size << ", Num Snowmen: " << num_snowmen << ", MPI Processes: " << size << "\n";
        std::cout << "Max Local Computation Time (across all ranks): " << max_local_compute_time << " seconds\n";
        std::cout << "Min Local Computation Time (across all ranks): " << min_local_compute_time << " seconds\n";
        std::cout << "Avg Local Computation Time (across all ranks): " << avg_local_compute_time << " seconds\n";
    }

    MPI_Finalize();
    return 0;
}
